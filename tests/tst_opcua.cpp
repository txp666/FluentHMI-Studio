#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include "open62541.h"

#include "comm/opcua/opcua_client.h"
#include "comm/opcua/opcua_pki.h"
#include "core/binding.h"
#include "core/command_encoder.h"
#include "core/opcua.h"
#include "core/project.h"
#include "core/project_diagnostics.h"
#include "core/project_logic.h"
#include "designer/opcua_browser_dialog.h"
#include "runtime/comm_diagnostics.h"
#include "runtime/fault_recorder.h"
#include "runtime/history_store.h"
#include "runtime/point_simulator.h"
#include "runtime/recipe_manager.h"
#include "runtime/runtime_context.h"
#include "runtime/runtime_surface.h"
#include "runtime/widgets/opcua_config_card.h"

#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEventLoop>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QTreeWidget>
#include <QtCore/QJsonObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtNetwork/QTcpServer>
#include <QtSql/QSqlDatabase>
#include <QtTest/QSignalSpy>
#include <QtTest/QtTest>
#include <QtWidgets/QApplication>

#include <atomic>
#include <cstring>
#include <functional>

using namespace fhmi;

namespace {

void silentLogCallback(void *, UA_LogLevel, UA_LogCategory, const char *, va_list) {}
void silentLogClear(UA_Logger *logger) { delete logger; }

UA_Logger *makeSilentLogger()
{
    auto *logger = new UA_Logger{};
    logger->log = silentLogCallback;
    logger->context = nullptr;
    logger->clear = silentLogClear;
    return logger;
}

quint16 findFreeTcpPort()
{
    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost, 0))
        return 0;
    const quint16 port = probe.serverPort();
    probe.close();
    return port;
}

UA_QualifiedName makeQName(UA_UInt16 ns, const char *name)
{
    UA_QualifiedName qn;
    qn.namespaceIndex = ns;
    qn.name = UA_STRING(const_cast<char *>(name));
    return qn;
}

UA_LocalizedText makeLocText(const char *text)
{
    return UA_LOCALIZEDTEXT(const_cast<char *>("en-US"), const_cast<char *>(text));
}

// Lightweight real in-process open62541 UA_Server on a dedicated QThread (strictly single-threaded access).
class LocalOpcUaServer
{
  public:
    struct Options
    {
        bool encrypted = false;
        QString username;
        QString password;
        QString pkiDir;
    };

    explicit LocalOpcUaServer(Options opt) : m_opt(std::move(opt)) {}
    ~LocalOpcUaServer() { stop(); }

    bool start(QString *error = nullptr)
    {
        m_port = findFreeTcpPort();
        if (m_port == 0) {
            if (error)
                *error = QStringLiteral("Unable to allocate free localhost TCP port");
            return false;
        }

        m_running.store(true);
        m_ready.store(false);
        m_startOk.store(false);

        m_thread = QThread::create([this]() { runServerLoop(); });
        m_thread->start();

        QElapsedTimer waitTimer;
        waitTimer.start();
        while (!m_ready.load() && waitTimer.elapsed() < 10000) {
            QThread::msleep(10);
        }
        if (!m_startOk.load()) {
            stop();
            if (error)
                *error = m_startError.isEmpty() ? QStringLiteral("UA_Server failed to start") : m_startError;
            return false;
        }
        return true;
    }

    void stop()
    {
        m_running.store(false);
        if (m_thread) {
            m_thread->wait(5000);
            delete m_thread;
            m_thread = nullptr;
        }
    }

    QString endpointUrl() const { return QStringLiteral("opc.tcp://127.0.0.1:%1").arg(m_port); }
    quint16 port() const { return m_port; }
    UA_UInt16 nsIndex() const { return m_nsIndex.load(); }
    QByteArray serverCertDer() const { return m_serverCertDer; }

    void execOnServerThread(std::function<void(UA_Server *)> task)
    {
        QMutexLocker lock(&m_taskMutex);
        m_tasks.append(std::move(task));
    }

    bool waitServerIdle(int timeoutMs = 2000)
    {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs) {
            {
                QMutexLocker lock(&m_taskMutex);
                if (m_tasks.isEmpty())
                    return true;
            }
            QThread::msleep(5);
        }
        return false;
    }

  private:
    void addScalarVariable(UA_Server *server, UA_NodeId parentId, const char *nodeStr, const char *displayName,
                           const UA_DataType *type, const void *initialVal, bool writable)
    {
        UA_VariableAttributes attr = UA_VariableAttributes_default;
        UA_Variant_setScalarCopy(&attr.value, initialVal, type);
        attr.displayName = makeLocText(displayName);
        attr.dataType = type->typeId;
        attr.accessLevel = UA_ACCESSLEVELMASK_READ | (writable ? UA_ACCESSLEVELMASK_WRITE : 0);
        attr.userAccessLevel = attr.accessLevel;

        UA_NodeId nid = UA_NODEID_STRING(m_nsIndex.load(), const_cast<char *>(nodeStr));
        UA_Server_addVariableNode(server, nid, parentId, UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                  makeQName(m_nsIndex.load(), displayName),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE), attr, nullptr, nullptr);
        UA_Variant_clear(&attr.value);
    }

    void runServerLoop()
    {
        UA_ServerConfig config;
        std::memset(&config, 0, sizeof(config));
        config.logging = makeSilentLogger();

        UA_ByteString cert = UA_BYTESTRING_NULL;
        UA_ByteString key = UA_BYTESTRING_NULL;
        UA_StatusCode rc = UA_STATUSCODE_GOOD;

        if (m_opt.encrypted) {
            const QByteArray subjCn = QByteArrayLiteral("CN=FluentHMI Test Server");
            const QByteArray subjO = QByteArrayLiteral("O=FluentHMI");
            const QByteArray sanUri = QByteArrayLiteral("URI:urn:open62541.server.application");
            const QByteArray sanDns = QByteArrayLiteral("DNS:localhost");
            const QByteArray sanIp = QByteArrayLiteral("IP:127.0.0.1");

            UA_String subject[2] = {
                UA_String{size_t(subjCn.size()), reinterpret_cast<UA_Byte *>(const_cast<char *>(subjCn.constData()))},
                UA_String{size_t(subjO.size()), reinterpret_cast<UA_Byte *>(const_cast<char *>(subjO.constData()))},
            };
            UA_String san[3] = {
                UA_String{size_t(sanUri.size()), reinterpret_cast<UA_Byte *>(const_cast<char *>(sanUri.constData()))},
                UA_String{size_t(sanDns.size()), reinterpret_cast<UA_Byte *>(const_cast<char *>(sanDns.constData()))},
                UA_String{size_t(sanIp.size()), reinterpret_cast<UA_Byte *>(const_cast<char *>(sanIp.constData()))},
            };
            UA_KeyValuePair kv[2];
            UA_UInt16 keyBits = 2048;
            UA_UInt16 days = 365;
            kv[0].key = makeQName(0, "key-size-bits");
            UA_Variant_setScalar(&kv[0].value, &keyBits, &UA_TYPES[UA_TYPES_UINT16]);
            kv[1].key = makeQName(0, "expires-in-days");
            UA_Variant_setScalar(&kv[1].value, &days, &UA_TYPES[UA_TYPES_UINT16]);
            UA_KeyValueMap params{2, kv};

            rc = UA_CreateCertificate(config.logging, subject, 2, san, 3, UA_CERTIFICATEFORMAT_DER, &params, &key,
                                      &cert);
            if (rc != UA_STATUSCODE_GOOD) {
                m_startError = QStringLiteral("UA_CreateCertificate failed: 0x%1").arg(rc, 8, 16, QLatin1Char('0'));
                UA_ServerConfig_clean(&config);
                m_ready.store(true);
                return;
            }
            m_serverCertDer = QByteArray(reinterpret_cast<const char *>(cert.data), qsizetype(cert.length));
            rc = UA_ServerConfig_setDefaultWithSecurityPolicies(&config, m_port, &cert, &key, nullptr, 0, nullptr, 0,
                                                                nullptr, 0);
            if (rc == UA_STATUSCODE_GOOD) {
                // Accept any client cert on the test server so tests focus on client-side PKI & Basic256Sha256 auth.
                UA_CertificateVerification_AcceptAll(&config.secureChannelPKI);
                UA_CertificateVerification_AcceptAll(&config.sessionPKI);
            }
        } else {
            rc = UA_ServerConfig_setMinimal(&config, m_port, nullptr);
        }

        if (rc != UA_STATUSCODE_GOOD) {
            m_startError = QStringLiteral("UA_ServerConfig failed: 0x%1").arg(rc, 8, 16, QLatin1Char('0'));
            UA_ByteString_clear(&cert);
            UA_ByteString_clear(&key);
            UA_ServerConfig_clean(&config);
            m_ready.store(true);
            return;
        }

        if (!m_opt.username.isEmpty()) {
            const QByteArray uUtf8 = m_opt.username.toUtf8();
            const QByteArray pUtf8 = m_opt.password.toUtf8();
            UA_UsernamePasswordLogin login;
            login.username = UA_String{size_t(uUtf8.size()), reinterpret_cast<UA_Byte *>(const_cast<char *>(uUtf8.constData()))};
            login.password = UA_String{size_t(pUtf8.size()), reinterpret_cast<UA_Byte *>(const_cast<char *>(pUtf8.constData()))};
            const UA_ByteString policyUri =
                UA_BYTESTRING(const_cast<char *>("http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256"));
            if (config.accessControl.clear)
                config.accessControl.clear(&config.accessControl);
            rc = UA_AccessControl_default(&config, false, &policyUri, 1, &login);
            if (rc != UA_STATUSCODE_GOOD) {
                m_startError = QStringLiteral("UA_AccessControl_default failed: 0x%1").arg(rc, 8, 16, QLatin1Char('0'));
                UA_ByteString_clear(&cert);
                UA_ByteString_clear(&key);
                UA_ServerConfig_clean(&config);
                m_ready.store(true);
                return;
            }
        }

        UA_ByteString_clear(&cert);
        UA_ByteString_clear(&key);

        UA_Server *server = UA_Server_newWithConfig(&config);
        if (!server) {
            m_startError = QStringLiteral("UA_Server_newWithConfig returned null");
            m_ready.store(true);
            return;
        }

        const UA_UInt16 ns = UA_Server_addNamespace(server, "urn:fluenthmi:test");
        m_nsIndex.store(ns);

        // Add Objects -> Motor folder + typed scalar variables
        UA_ObjectAttributes folderAttr = UA_ObjectAttributes_default;
        folderAttr.displayName = makeLocText("Motor");
        UA_NodeId folderId = UA_NODEID_STRING(ns, const_cast<char *>("Motor"));
        UA_Server_addObjectNode(server, folderId, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), makeQName(ns, "Motor"),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_FOLDERTYPE), folderAttr, nullptr, nullptr);

        UA_Double initTemp = 42.5;
        UA_Int16 initSpeed = 1200;
        UA_Boolean initRun = false;
        UA_String initMode = UA_STRING(const_cast<char *>("Standby"));
        UA_Int64 initBigInt = 9007199254740993LL;
        UA_UInt64 initBigUInt = 18446744073709551614ULL;

        addScalarVariable(server, folderId, "Motor.Temperature", "Temperature", &UA_TYPES[UA_TYPES_DOUBLE], &initTemp,
                          false);
        addScalarVariable(server, folderId, "Motor.Speed", "Speed", &UA_TYPES[UA_TYPES_INT16], &initSpeed, true);
        addScalarVariable(server, folderId, "Motor.Run", "Run", &UA_TYPES[UA_TYPES_BOOLEAN], &initRun, true);
        addScalarVariable(server, folderId, "Motor.Mode", "Mode", &UA_TYPES[UA_TYPES_STRING], &initMode, true);
        addScalarVariable(server, folderId, "Motor.BigCounter", "BigCounter", &UA_TYPES[UA_TYPES_INT64], &initBigInt,
                          true);
        addScalarVariable(server, folderId, "Motor.BigUnsigned", "BigUnsigned", &UA_TYPES[UA_TYPES_UINT64],
                          &initBigUInt, true);

        rc = UA_Server_run_startup(server);
        if (rc != UA_STATUSCODE_GOOD) {
            m_startError = QStringLiteral("UA_Server_run_startup failed: 0x%1").arg(rc, 8, 16, QLatin1Char('0'));
            UA_Server_delete(server);
            m_ready.store(true);
            return;
        }

        m_startOk.store(true);
        m_ready.store(true);

        while (m_running.load()) {
            QList<std::function<void(UA_Server *)>> pending;
            {
                QMutexLocker lock(&m_taskMutex);
                pending.swap(m_tasks);
            }
            for (const auto &fn : pending) {
                fn(server);
            }
            UA_Server_run_iterate(server, false);
            QThread::msleep(5);
        }

        UA_Server_run_shutdown(server);
        UA_Server_delete(server);
    }

    Options m_opt;
    quint16 m_port = 0;
    QThread *m_thread = nullptr;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_ready{false};
    std::atomic<bool> m_startOk{false};
    std::atomic<UA_UInt16> m_nsIndex{2};
    QString m_startError;
    QByteArray m_serverCertDer;
    QMutex m_taskMutex;
    QList<std::function<void(UA_Server *)>> m_tasks;
};

} // namespace

class TestOpcUa : public QObject
{
    Q_OBJECT

  private slots:
    void nodeIdParsingAndProjectValidation()
    {
        OpcUa::NodeId nid;
        QString err;

        QVERIFY2(OpcUa::parseNodeId(QStringLiteral("i=2258"), &nid, &err), qPrintable(err));
        QCOMPARE(nid.ns, quint16(0));
        QCOMPARE(nid.idType, OpcUa::NodeId::IdType::Numeric);
        QCOMPARE(nid.numericId, quint32(2258));
        QCOMPARE(nid.canonical, QStringLiteral("ns=0;i=2258"));

        QVERIFY2(OpcUa::parseNodeId(QStringLiteral("ns=3;s=\"DB1\".\"Temp\""), &nid, &err), qPrintable(err));
        QCOMPARE(nid.ns, quint16(3));
        QCOMPARE(nid.idType, OpcUa::NodeId::IdType::String);
        QCOMPARE(nid.stringId, QStringLiteral("\"DB1\".\"Temp\""));
        QCOMPARE(nid.canonical, QStringLiteral("ns=3;s=\"DB1\".\"Temp\""));

        QVERIFY2(OpcUa::parseNodeId(QStringLiteral("ns=2;g=09087e75-8e5e-499b-954f-f2a9603db28a"), &nid, &err),
                 qPrintable(err));
        QCOMPARE(nid.idType, OpcUa::NodeId::IdType::Guid);
        QCOMPARE(nid.canonical, QStringLiteral("ns=2;g=09087e75-8e5e-499b-954f-f2a9603db28a"));

        QVERIFY2(OpcUa::parseNodeId(QStringLiteral("ns=4;b=AQIDBA=="), &nid, &err), qPrintable(err));
        QCOMPARE(nid.idType, OpcUa::NodeId::IdType::ByteString);
        QCOMPARE(nid.byteStringId, QByteArray("\x01\x02\x03\x04", 4));
        QCOMPARE(nid.canonical, QStringLiteral("ns=4;b=AQIDBA=="));

        QVERIFY(!OpcUa::parseNodeId(QStringLiteral(""), &nid, &err));
        QVERIFY(!OpcUa::parseNodeId(QStringLiteral("ns=70000;i=1"), &nid, &err));
        QVERIFY(!OpcUa::parseNodeId(QStringLiteral("ns=2;s="), &nid, &err));
        QVERIFY(!OpcUa::parseNodeId(QStringLiteral("ns=2;g=not-a-guid"), &nid, &err));
        QVERIFY(!OpcUa::parseNodeId(QStringLiteral("ns=2;b=***"), &nid, &err));
        QVERIFY(!OpcUa::parseNodeId(QStringLiteral("ns=+1;i=1"), &nid, &err));
        QVERIFY(!OpcUa::parseNodeId(QStringLiteral("ns=0;i=0"), &nid, &err));

        // Config validation: securityPolicy/Mode coupling and URL scheme.
        QVERIFY(OpcUa::config(QJsonObject{{QStringLiteral("endpointUrl"), QStringLiteral("opc.tcp://127.0.0.1:4840")}})
                    .has_value());
        QVERIFY(!OpcUa::config(QJsonObject{{QStringLiteral("endpointUrl"), QStringLiteral("http://127.0.0.1:4840")}})
                     .has_value());
        QVERIFY(!OpcUa::config(
                     QJsonObject{{QStringLiteral("endpointUrl"), QStringLiteral("opc.tcp://user:pass@127.0.0.1:4840")}})
                     .has_value());

        // Project::toJson() must strip any transient OPC UA password from OpcUaConfigCard widgets.
        Project secretProj;
        secretProj.widgets = QJsonArray{QJsonObject{
            {QStringLiteral("id"), QStringLiteral("ua_sec")},
            {QStringLiteral("type"), QStringLiteral("OpcUaConfigCard")},
            {QStringLiteral("properties"),
             QJsonObject{{QStringLiteral("endpointUrl"), QStringLiteral("opc.tcp://127.0.0.1:4840")},
                         {QStringLiteral("authMode"), QStringLiteral("Username")},
                         {QStringLiteral("username"), QStringLiteral("admin")},
                         {QStringLiteral("password"), QStringLiteral("topsecret")}}}}};
        const QJsonObject exportedProps =
            secretProj.toJson().value(QStringLiteral("widgets")).toArray().first().toObject()
                .value(QStringLiteral("properties")).toObject();
        QVERIFY(!exportedProps.contains(QStringLiteral("password")));
        QVERIFY(!OpcUa::config(QJsonObject{{QStringLiteral("endpointUrl"), QStringLiteral("opc.tcp://127.0.0.1:4840")},
                                           {QStringLiteral("securityPolicy"), QStringLiteral("None")},
                                           {QStringLiteral("securityMode"), QStringLiteral("SignAndEncrypt")}})
                     .has_value());
        QVERIFY(!OpcUa::config(QJsonObject{{QStringLiteral("endpointUrl"), QStringLiteral("opc.tcp://127.0.0.1:4840")},
                                           {QStringLiteral("securityPolicy"), QStringLiteral("Basic256Sha256")},
                                           {QStringLiteral("securityMode"), QStringLiteral("None")}})
                     .has_value());

        // Load examples/opcua-demo.uidp and verify UIDP 1.5 format + zero diagnostics issues.
        Project demo;
        QVERIFY2(Project::load(QStringLiteral(FHMI_EXAMPLES_DIR "/opcua-demo.uidp"), &demo, &err), qPrintable(err));
        QCOMPARE(Project::formatVersion(demo.widgets, demo.logic, demo.frameTemplates, demo.enumTables),
                 QStringLiteral("1.5"));
        const auto issues = inspectProject(demo).issues;
        QVERIFY2(issues.isEmpty(),
                 qPrintable(issues.isEmpty() ? QString() : issues.first().message));
    }

    void browseSubscriptionTypedWriteAndReadback()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        LocalOpcUaServer server(LocalOpcUaServer::Options{});
        QString srvErr;
        QVERIFY2(server.start(&srvErr), qPrintable(srvErr));
        const int ns = int(server.nsIndex());

        // 1. Async address-space browse (ObjectsFolder -> Motor -> scalar variables).
        OpcUa::Config browseCfg;
        browseCfg.endpointUrl = server.endpointUrl();
        browseCfg.timeoutMs = 3000;

        bool rootDone = false;
        QList<OpcUa::BrowseNode> rootNodes;
        QString browseErr;
        OpcUaClient::browseEndpointAsync(
            browseCfg, QString(), this,
            [&](QList<OpcUa::BrowseNode> nodes, QString error) {
                rootNodes = std::move(nodes);
                browseErr = std::move(error);
                rootDone = true;
            },
            tempDir.filePath(QStringLiteral("pki")));
        QTRY_VERIFY_WITH_TIMEOUT(rootDone, 5000);
        QVERIFY2(browseErr.isEmpty(), qPrintable(browseErr));

        QString motorFolderId;
        for (const auto &node : rootNodes) {
            if (node.displayName == QLatin1String("Motor") && node.nodeClass == QLatin1String("Object")) {
                motorFolderId = node.nodeId;
                QVERIFY(node.hasChildren);
            }
        }
        QVERIFY(!motorFolderId.isEmpty());

        bool motorDone = false;
        QList<OpcUa::BrowseNode> motorNodes;
        OpcUaClient::browseEndpointAsync(
            browseCfg, motorFolderId, this,
            [&](QList<OpcUa::BrowseNode> nodes, QString error) {
                motorNodes = std::move(nodes);
                browseErr = std::move(error);
                motorDone = true;
            },
            tempDir.filePath(QStringLiteral("pki")));
        QTRY_VERIFY_WITH_TIMEOUT(motorDone, 5000);
        QVERIFY2(browseErr.isEmpty(), qPrintable(browseErr));

        QHash<QString, OpcUa::BrowseNode> byName;
        for (const auto &n : motorNodes)
            byName.insert(n.displayName, n);
        QVERIFY(byName.contains(QStringLiteral("Temperature")));
        QCOMPARE(byName.value(QStringLiteral("Temperature")).dataType, QStringLiteral("Double"));
        QCOMPARE(byName.value(QStringLiteral("Temperature")).writable, false);
        QVERIFY(byName.contains(QStringLiteral("Speed")));
        QCOMPARE(byName.value(QStringLiteral("Speed")).dataType, QStringLiteral("Int16"));
        QCOMPARE(byName.value(QStringLiteral("Speed")).writable, true);
        QVERIFY(byName.contains(QStringLiteral("BigCounter")));
        QCOMPARE(byName.value(QStringLiteral("BigCounter")).value.toLongLong(), 9007199254740993LL);
        QVERIFY(byName.contains(QStringLiteral("BigUnsigned")));
        QCOMPARE(byName.value(QStringLiteral("BigUnsigned")).value.toULongLong(), 18446744073709551614ULL);

        // 2. Live RuntimeContext + Subscription + Auto typed write + RecipeManager + Automation + FaultRecorder + CommDiagnostics
        Project project;
        project.appName = QStringLiteral("OpcUaLiveTest");
        const auto makePoint = [&](const QString &name, const QString &nodeStr, const QString &dt,
                                   const QString &access = QStringLiteral("RW")) {
            QJsonObject opc{{QStringLiteral("nodeId"), QStringLiteral("ns=%1;s=%2").arg(ns).arg(nodeStr)},
                            {QStringLiteral("dataType"), dt},
                            {QStringLiteral("samplingMs"), 50}};
            if (access == QLatin1String("R"))
                opc.insert(QStringLiteral("access"), QStringLiteral("R"));
            return QJsonObject{{QStringLiteral("name"), name},
                               {QStringLiteral("binding"), QJsonObject{{QStringLiteral("parseMode"), ParseMode::OpcUa},
                                                                       {QStringLiteral("sourceCardId"), QStringLiteral("ua1")},
                                                                       {QStringLiteral("opcua"), opc}}}};
        };
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("ua1")},
                        {QStringLiteral("type"), QStringLiteral("OpcUaConfigCard")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 440}, {QStringLiteral("h"), 250}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("title"), QStringLiteral("Test PLC")},
                                     {QStringLiteral("endpointUrl"), server.endpointUrl()},
                                     {QStringLiteral("publishingIntervalMs"), 50},
                                     {QStringLiteral("samplingIntervalMs"), 50},
                                     {QStringLiteral("autoConnect"), true},
                                     {QStringLiteral("autoReconnect"), true}}}}};
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{makePoint(QStringLiteral("Temp"), QStringLiteral("Motor.Temperature"), QStringLiteral("Double"),
                                  QStringLiteral("R")),
                        // Use "Auto" dataType on Speed to verify automatic server DataType discovery (Int16)!
                        makePoint(QStringLiteral("Speed"), QStringLiteral("Motor.Speed"), QStringLiteral("Auto")),
                        makePoint(QStringLiteral("Run"), QStringLiteral("Motor.Run"), QStringLiteral("Boolean")),
                        makePoint(QStringLiteral("Mode"), QStringLiteral("Motor.Mode"), QStringLiteral("String")),
                        makePoint(QStringLiteral("BigCounter"), QStringLiteral("Motor.BigCounter"),
                                  QStringLiteral("Int64")),
                        QJsonObject{{QStringLiteral("name"), QStringLiteral("AutoTrigger")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), false}}}},
            {QStringLiteral("rules"),
             QJsonArray{QJsonObject{
                 {QStringLiteral("id"), QStringLiteral("r_ua")},
                 {QStringLiteral("name"), QStringLiteral("BoostSpeed")},
                 {QStringLiteral("enabled"), true},
                 {QStringLiteral("trigger"), AutomationTrigger::ConditionRising},
                 {QStringLiteral("condition"), QStringLiteral("T['AutoTrigger']")},
                 {QStringLiteral("actions"),
                  QJsonArray{QJsonObject{{QStringLiteral("kind"), AutomationActionKind::WritePoint},
                                         {QStringLiteral("target"), QStringLiteral("Speed")},
                                         {QStringLiteral("expression"), QStringLiteral("1650")}}}}}}}};

        RuntimeSurface surface;
        surface.build(project);
        auto *ctx = surface.context();
        ctx->opcuaClient()->setPkiDirForTest(tempDir.filePath(QStringLiteral("pki")));
        ctx->setActive(true);

        // Wait for live subscription to deliver initial samples from UA_Server.
        QTRY_COMPARE_WITH_TIMEOUT(ctx->projectData()->sample(QStringLiteral("Speed")).quality, DataQuality::Current,
                                  6000);
        QCOMPARE(ctx->projectData()->sample(QStringLiteral("Speed")).value.toInt(), 1200);
        QTRY_COMPARE_WITH_TIMEOUT(ctx->projectData()->sample(QStringLiteral("Temp")).quality, DataQuality::Current,
                                  4000);
        QVERIFY(qFuzzyCompare(ctx->projectData()->sample(QStringLiteral("Temp")).value.toDouble(), 42.5));
        QTRY_COMPARE_WITH_TIMEOUT(ctx->projectData()->sample(QStringLiteral("Run")).quality, DataQuality::Current,
                                  4000);
        QCOMPARE(ctx->projectData()->sample(QStringLiteral("Run")).value.toBool(), false);
        QTRY_COMPARE_WITH_TIMEOUT(ctx->projectData()->sample(QStringLiteral("Mode")).value.toString(),
                                  QStringLiteral("Standby"), 4000);
        QTRY_COMPARE_WITH_TIMEOUT(ctx->projectData()->sample(QStringLiteral("BigCounter")).value.toLongLong(),
                                  9007199254740993LL, 4000);

        // Server-side update must push via Subscription without manual polling!
        server.execOnServerThread([ns](UA_Server *srv) {
            UA_Double nextTemp = 68.25;
            UA_Variant val;
            UA_Variant_setScalar(&val, &nextTemp, &UA_TYPES[UA_TYPES_DOUBLE]);
            UA_Server_writeValue(srv, UA_NODEID_STRING(UA_UInt16(ns), const_cast<char *>("Motor.Temperature")), val);
        });
        QTRY_VERIFY_WITH_TIMEOUT(
            qFuzzyCompare(ctx->projectData()->sample(QStringLiteral("Temp")).value.toDouble(), 68.25), 4000);

        // Arm FaultRecorder to verify OPC UA writes log operation events.
        auto *fault = ctx->faultRecorder();
        FaultRecorder::Config fcfg = fault->config();
        fcfg.outputDir = tempDir.filePath(QStringLiteral("faults"));
        fcfg.captureOperations = true;
        fault->setConfig(fcfg);
        QVERIFY(fault->setArmed(true));

        // Read-only point write must be rejected cleanly.
        QString writeErr;
        QVERIFY(!ctx->writeDataPoint(QStringLiteral("Temp"), 99.0, &writeErr));

        // Auto-typed write to Int16 Speed + Boolean Run + String Mode via RecipeManager with readback verification!
        auto *recipes = ctx->recipeManager();
        recipes->setStorageFilePathForTest(tempDir.filePath(QStringLiteral("recipes.json")));
        const QString rid = recipes->createRecipeFromCurrent(QStringLiteral("Production"));
        QVERIFY(!rid.isEmpty());
        auto recOpt = recipes->recipeById(rid);
        QVERIFY(recOpt.has_value());
        // Temp is read-only so RecipeManager must NOT include it; Speed/Run/Mode/BigCounter/AutoTrigger are writable.
        for (auto &it : recOpt->items) {
            QVERIFY(it.pointName != QLatin1String("Temp"));
            if (it.pointName == QLatin1String("Speed"))
                it.targetValue = QStringLiteral("1450");
            else if (it.pointName == QLatin1String("Run"))
                it.targetValue = QStringLiteral("true");
            else if (it.pointName == QLatin1String("Mode"))
                it.targetValue = QStringLiteral("Running");
        }
        QVERIFY2(recipes->saveRecipe(*recOpt, &writeErr), qPrintable(writeErr));

        QSignalSpy recipeDone(recipes, &RecipeManager::executionFinished);
        RecipeManager::ExecutionOptions opts;
        opts.stepIntervalMs = 20;
        opts.verifyReadback = true;
        opts.verifyTimeoutMs = 4000;
        opts.stopOnError = true;
        QVERIFY2(recipes->startApply(rid, {QStringLiteral("Speed"), QStringLiteral("Run"), QStringLiteral("Mode")},
                                     opts, &writeErr),
                 qPrintable(writeErr));
        QTRY_COMPARE_WITH_TIMEOUT(recipeDone.count(), 1, 6000);
        QVERIFY2(recipeDone.first().first().toBool(), qPrintable(recipes->executionSummary().statusMessage));
        QCOMPARE(ctx->projectData()->sample(QStringLiteral("Speed")).value.toInt(), 1450);
        QCOMPARE(ctx->projectData()->sample(QStringLiteral("Run")).value.toBool(), true);
        QCOMPARE(ctx->projectData()->sample(QStringLiteral("Mode")).value.toString(), QStringLiteral("Running"));

        // AutomationEngine::WritePoint over OPC UA!
        QVERIFY(ctx->projectData()->setParameter(QStringLiteral("AutoTrigger"), QStringLiteral("true")));
        QTRY_COMPARE_WITH_TIMEOUT(ctx->projectData()->sample(QStringLiteral("Speed")).value.toInt(), 1650, 4000);

        // Verify CommDiagnostics tracked OPC UA connection as connected & Healthy with telemetry.
        const auto diagRows = ctx->commDiagnostics()->snapshot();
        bool foundOpcUaDiag = false;
        for (const auto &row : diagRows) {
            if (row.connectionId == QLatin1String("ua1")) {
                foundOpcUaDiag = true;
                QCOMPARE(row.protocol, QStringLiteral("OPC UA"));
                QVERIFY(row.connected);
                QVERIFY(row.totalRequests > 0);
                QCOMPARE(row.health, CommDiagnostics::Health::Healthy);
            }
        }
        QVERIFY(foundOpcUaDiag);

        // Verify simulation write isolation intercepts OPC UA writes and loops back to simulated point.
        auto *sim = ctx->pointSimulator();
        PointSimulator::ChannelConfig simCfg;
        simCfg.mode = PointSimulator::Mode::Manual;
        simCfg.manualValue = 500.0;
        sim->setWriteIsolationEnabled(true);
        sim->setLoopbackWritesToManualPoints(true);
        sim->setChannel(QStringLiteral("Speed"), simCfg);
        sim->setRunning(true);
        QCOMPARE(ctx->projectData()->sample(QStringLiteral("Speed")).value.toDouble(), 500.0);

        QSignalSpy isoSpy(ctx, &RuntimeContext::writeIsolated);
        QString isoErr;
        QVERIFY(!ctx->writeDataPoint(QStringLiteral("Speed"), 888, &isoErr));
        QCOMPARE(isoSpy.count(), 1);
        QCOMPARE(ctx->projectData()->sample(QStringLiteral("Speed")).value.toDouble(), 888.0);
        sim->stopAll();

        // Verify FaultRecorder captured the OPC UA write operations.
        QVERIFY(fault->triggerManual(QStringLiteral("OpcUaOpCheck")));
        fault->stop();
        const auto faultRecs = HistoryStore::listFaultRecords(fault->effectiveSqlitePath(), &writeErr);
        QCOMPARE(faultRecs.size(), 1);
        const auto events = HistoryStore::queryFaultEvents(fault->effectiveSqlitePath(), faultRecs.first().id, &writeErr);
        int opCount = 0;
        for (const auto &ev : events) {
            if (ev.kind == FaultEventKind::Operation)
                ++opCount;
        }
        QVERIFY2(opCount >= 4, qPrintable(QStringLiteral("Expected >=4 ops, got %1").arg(opCount)));

        ctx->setActive(false);
        ctx->clear();
        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void encryptedBasic256Sha256AndUsernameAuth()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString pkiDir = tempDir.filePath(QStringLiteral("pki"));

        LocalOpcUaServer::Options srvOpt;
        srvOpt.encrypted = true;
        srvOpt.username = QStringLiteral("admin");
        srvOpt.password = QStringLiteral("secret123");
        srvOpt.pkiDir = tempDir.filePath(QStringLiteral("server_pki"));

        LocalOpcUaServer server(srvOpt);
        QString srvErr;
        QVERIFY2(server.start(&srvErr), qPrintable(srvErr));
        const int ns = int(server.nsIndex());

        OpcUaClient client;
        client.setPkiDirForTest(pkiDir);

        QSignalSpy untrustedSpy(&client, &OpcUaClient::untrustedCertificate);
        QSignalSpy sampleSpy(&client, &OpcUaClient::sampleReceived);

        // Configure strict trust (trustAnyServerCertificate = false) + Basic256Sha256 SignAndEncrypt + Username/Password
        QJsonObject props{{QStringLiteral("endpointUrl"), server.endpointUrl()},
                          {QStringLiteral("securityPolicy"), QStringLiteral("Basic256Sha256")},
                          {QStringLiteral("securityMode"), QStringLiteral("SignAndEncrypt")},
                          {QStringLiteral("authMode"), QStringLiteral("Username")},
                          {QStringLiteral("username"), QStringLiteral("admin")},
                          {QStringLiteral("password"), QStringLiteral("secret123")},
                          {QStringLiteral("trustAnyServerCertificate"), false},
                          {QStringLiteral("publishingIntervalMs"), 50},
                          {QStringLiteral("samplingIntervalMs"), 50},
                          {QStringLiteral("autoConnect"), false},
                          {QStringLiteral("autoReconnect"), false}};
        client.configure(QStringLiteral("sec1"), props);

        OpcUa::Point speedPt;
        QVERIFY(OpcUa::parseNodeId(QStringLiteral("ns=%1;s=Motor.Speed").arg(ns), &speedPt.nodeId));
        speedPt.dataType = QStringLiteral("Int16");
        client.setNeeds({OpcUa::Need{QStringLiteral("sec1"), speedPt}});

        // First open must fail due to untrusted server certificate and emit untrustedCertificate with DER bytes!
        client.open(QStringLiteral("sec1"));
        QTRY_VERIFY_WITH_TIMEOUT(untrustedSpy.count() >= 1, 8000);
        QVERIFY(!client.connected(QStringLiteral("sec1")));

        const QByteArray serverDer = untrustedSpy.first().at(3).toByteArray();
        QVERIFY(!serverDer.isEmpty());
        QCOMPARE(serverDer, server.serverCertDer());

        // Trust server cert via PKI and reconnect over Basic256Sha256 SignAndEncrypt!
        QString trustErr;
        QVERIFY2(client.trustServerCertificate(QStringLiteral("sec1"), serverDer, &trustErr), qPrintable(trustErr));
        sampleSpy.clear();
        client.open(QStringLiteral("sec1"));
        QTRY_VERIFY_WITH_TIMEOUT(client.connected(QStringLiteral("sec1")), 8000);
        QTRY_VERIFY_WITH_TIMEOUT(!sampleSpy.isEmpty() &&
                                     sampleSpy.last().first().value<OpcUa::Sample>().quality == QLatin1String("good") &&
                                     sampleSpy.last().first().value<OpcUa::Sample>().value.toInt() == 1200,
                                 5000);

        // Write over encrypted channel and confirm round-trip!
        OpcUa::Command cmd;
        cmd.targetId = QStringLiteral("sec1");
        cmd.point = speedPt;
        cmd.value = 1777;
        QString writeErr;
        QVERIFY2(client.write(cmd, &writeErr), qPrintable(writeErr));
        QTRY_VERIFY_WITH_TIMEOUT(!sampleSpy.isEmpty() &&
                                     sampleSpy.last().first().value<OpcUa::Sample>().quality == QLatin1String("good") &&
                                     sampleSpy.last().first().value<OpcUa::Sample>().value.toInt() == 1777,
                                 5000);

        // Verify persistent client X.509 certificate + key were generated in pkiDir.
        QVERIFY(QFile::exists(QDir(pkiDir).filePath(QStringLiteral("client_cert.der"))));
        QVERIFY(QFile::exists(QDir(pkiDir).filePath(QStringLiteral("client_key.der"))));

        client.close(QStringLiteral("sec1"));
        client.clear();
    }

    void browserDialogAndCardUi()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        LocalOpcUaServer server(LocalOpcUaServer::Options{});
        QString srvErr;
        QVERIFY2(server.start(&srvErr), qPrintable(srvErr));

        Project project;
        project.appName = QStringLiteral("OpcUaUiTest");
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("uaCard")},
                        {QStringLiteral("type"), QStringLiteral("OpcUaConfigCard")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 440}, {QStringLiteral("h"), 250}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("title"), QStringLiteral("Line PLC")},
                                     {QStringLiteral("endpointUrl"), server.endpointUrl()},
                                     {QStringLiteral("autoConnect"), false},
                                     {QStringLiteral("autoReconnect"), false}}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("uaCard2")},
                        {QStringLiteral("type"), QStringLiteral("OpcUaConfigCard")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 460}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 440}, {QStringLiteral("h"), 250}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("title"), QStringLiteral("Aux PLC")},
                                     {QStringLiteral("endpointUrl"), QStringLiteral("opc.tcp://127.0.0.1:48499")},
                                     {QStringLiteral("autoConnect"), false},
                                     {QStringLiteral("autoReconnect"), false}}}}};

        // 1. Test OpcUaConfigCardWidget live connect & disconnect UI.
        RuntimeSurface surface;
        surface.build(project);
        surface.context()->opcuaClient()->setPkiDirForTest(tempDir.filePath(QStringLiteral("pki")));
        surface.context()->setActive(true);
        auto *card = surface.context()->registeredWidget(QStringLiteral("uaCard"));
        QVERIFY(card);
        auto *btn = card->findChild<QPushButton *>(QStringLiteral("opcuaConnectButton"));
        QVERIFY(btn);
        btn->click();
        QTRY_VERIFY_WITH_TIMEOUT(surface.context()->opcuaClient()->connected(QStringLiteral("uaCard")), 6000);
        btn->click();
        QTRY_VERIFY_WITH_TIMEOUT(!surface.context()->opcuaClient()->connected(QStringLiteral("uaCard")), 4000);
        surface.context()->setActive(false);

        // 2. Test OpcUaBrowserDialog browsing live server, expanding Motor folder, selecting all, and generating points.
        OpcUaBrowserDialog dlg(project, OpcUaBrowserDialog::Mode::BatchImportPoints, nullptr, QStringLiteral("uaCard"));
        dlg.setPkiDirForTest(tempDir.filePath(QStringLiteral("pki")));
        dlg.connectAndBrowse();

        auto *tree = dlg.findChild<QTreeWidget *>(QStringLiteral("opcuaAddressTree"));
        auto *table = dlg.findChild<QTableWidget *>(QStringLiteral("opcuaVariableTable"));
        auto *selectAllBtn = dlg.findChild<QPushButton *>(QStringLiteral("opcuaSelectAllButton"));
        auto *cardCombo = dlg.findChild<FluentQt::ComboBox *>(QStringLiteral("opcuaBrowseCardCombo"));
        QVERIFY(tree);
        QVERIFY(table);
        QVERIFY(selectAllBtn);
        QVERIFY(cardCombo);

        QTreeWidgetItem *motorItem = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(([&]() {
            if (tree->topLevelItemCount() == 0)
                return false;
            QTreeWidgetItem *root = tree->topLevelItem(0);
            for (int i = 0; i < root->childCount(); ++i) {
                if (root->child(i)->text(0) == QLatin1String("Motor")) {
                    motorItem = root->child(i);
                    return true;
                }
            }
            return false;
        })(), 6000);
        QVERIFY(motorItem);

        // Click & expand Motor folder -> loads 6 scalar variables into right-hand table.
        tree->setCurrentItem(motorItem);
        motorItem->setExpanded(true);
        QTRY_VERIFY_WITH_TIMEOUT(table->rowCount() >= 6, 6000);

        selectAllBtn->click();
        const QList<QJsonObject> points = dlg.selectedPointObjects();
        QCOMPARE(points.size(), 6);
        bool sawTempReadOnly = false;
        for (const QJsonObject &pt : points) {
            const QJsonObject b = pt.value(QStringLiteral("binding")).toObject();
            QCOMPARE(b.value(QStringLiteral("parseMode")).toString(), ParseMode::OpcUa);
            QCOMPARE(b.value(QStringLiteral("sourceCardId")).toString(), QStringLiteral("uaCard"));
            if (pt.value(QStringLiteral("name")).toString() == QLatin1String("Temperature")) {
                QCOMPARE(b.value(QStringLiteral("opcua")).toObject().value(QStringLiteral("access")).toString(),
                         QStringLiteral("R"));
                sawTempReadOnly = true;
            }
        }
        QVERIFY(sawTempReadOnly);

        // 3. Switching to another card must clear cached tree, variable table, and prior selections.
        const int secondIdx = cardCombo->findData(QStringLiteral("uaCard2"));
        QVERIFY(secondIdx >= 0);
        cardCombo->setCurrentIndex(secondIdx);
        QCOMPARE(tree->topLevelItemCount(), 0);
        QCOMPARE(table->rowCount(), 0);
        QVERIFY(dlg.selectedPointObjects().isEmpty());
    }

    void codexReviewRegressions()
    {
        // 1. Nested OpcUaConfigCard password must be stripped recursively on Project::toJson().
        {
            Project project;
            project.appName = QStringLiteral("NestedSecretTest");
            project.widgets = QJsonArray{QJsonObject{
                {QStringLiteral("id"), QStringLiteral("grp1")},
                {QStringLiteral("type"), QStringLiteral("Group")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 0}, {QStringLiteral("y"), 0},
                                                         {QStringLiteral("w"), 500}, {QStringLiteral("h"), 300}}},
                {QStringLiteral("children"),
                 QJsonArray{QJsonObject{
                     {QStringLiteral("id"), QStringLiteral("nestedUa")},
                     {QStringLiteral("type"), QStringLiteral("OpcUaConfigCard")},
                     {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                              {QStringLiteral("w"), 440}, {QStringLiteral("h"), 250}}},
                     {QStringLiteral("properties"),
                      QJsonObject{{QStringLiteral("endpointUrl"), QStringLiteral("opc.tcp://127.0.0.1:4840")},
                                  {QStringLiteral("authMode"), QStringLiteral("Username")},
                                  {QStringLiteral("username"), QStringLiteral("operator")},
                                  {QStringLiteral("password"), QStringLiteral("top-secret-nested")}}}}}}}};

            const QJsonObject saved = project.toJson();
            const QJsonArray children =
                saved.value(QStringLiteral("widgets")).toArray().at(0).toObject().value(QStringLiteral("children")).toArray();
            QCOMPARE(children.size(), 1);
            const QJsonObject props = children.at(0).toObject().value(QStringLiteral("properties")).toObject();
            QCOMPARE(props.value(QStringLiteral("username")).toString(), QStringLiteral("operator"));
            QVERIFY(!props.contains(QStringLiteral("password")));
        }

        // 2. CommandEncoder::buttonFromProperties preserves whitespace for String nodes while trimming Int16 inputs.
        {
            const QJsonObject strProps{
                {QStringLiteral("commandMode"), ParseMode::OpcUa},
                {QStringLiteral("commandTargetId"), QStringLiteral("ua1")},
                {QStringLiteral("opcuaInputId"), QStringLiteral("in1")},
                {QStringLiteral("opcuaCommand"), QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("ns=2;s=Motor.Mode")},
                                                             {QStringLiteral("dataType"), QStringLiteral("String")}}}};
            const auto strRes = CommandEncoder::buttonFromProperties(
                strProps, [](const QString &) -> std::optional<CommandEncoder::InputValue> {
                    return CommandEncoder::InputValue{QStringLiteral(" batch-01 "), QStringLiteral("Batch")};
                });
            QVERIFY2(strRes.command.has_value(), qPrintable(strRes.error));
            QCOMPARE(strRes.command->opcua.value.toString(), QStringLiteral(" batch-01 "));

            const QJsonObject intProps{
                {QStringLiteral("commandMode"), ParseMode::OpcUa},
                {QStringLiteral("commandTargetId"), QStringLiteral("ua1")},
                {QStringLiteral("opcuaInputId"), QStringLiteral("in1")},
                {QStringLiteral("opcuaCommand"), QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("ns=2;s=Motor.Speed")},
                                                             {QStringLiteral("dataType"), QStringLiteral("Int16")}}}};
            const auto intRes = CommandEncoder::buttonFromProperties(
                intProps, [](const QString &) -> std::optional<CommandEncoder::InputValue> {
                    return CommandEncoder::InputValue{QStringLiteral(" 1500 "), QStringLiteral("Speed")};
                });
            QVERIFY2(intRes.command.has_value(), qPrintable(intRes.error));
            QCOMPARE(intRes.command->opcua.value.toInt(), 1500);
        }

        // 3. Constant subscribed node with 1-hour-old sourceTimestamp + staleAfterMs=250 stays Current past 650ms
        //    without spamming valuesChanged, and expires on disconnect.
        {
            QTemporaryDir tempDir;
            QVERIFY(tempDir.isValid());
            LocalOpcUaServer server(LocalOpcUaServer::Options{});
            QString srvErr;
            QVERIFY2(server.start(&srvErr), qPrintable(srvErr));
            const int ns = int(server.nsIndex());

            server.execOnServerThread([ns](UA_Server *srv) {
                UA_DataValue dv;
                UA_DataValue_init(&dv);
                UA_String val = UA_STRING(const_cast<char *>("ConstantBatch"));
                UA_Variant_setScalarCopy(&dv.value, &val, &UA_TYPES[UA_TYPES_STRING]);
                dv.hasValue = UA_TRUE;
                dv.status = UA_STATUSCODE_GOOD;
                dv.hasStatus = UA_TRUE;
                dv.sourceTimestamp = UA_DateTime_now() - static_cast<UA_DateTime>(3600LL * UA_DATETIME_SEC);
                dv.hasSourceTimestamp = UA_TRUE;
                UA_Server_writeDataValue(srv, UA_NODEID_STRING(UA_UInt16(ns), const_cast<char *>("Motor.Mode")), dv);
                UA_DataValue_clear(&dv);
            });
            QVERIFY(server.waitServerIdle());

            Project project;
            project.appName = QStringLiteral("OpcUaFreshnessTest");
            project.widgets = QJsonArray{QJsonObject{
                {QStringLiteral("id"), QStringLiteral("ua1")},
                {QStringLiteral("type"), QStringLiteral("OpcUaConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 0}, {QStringLiteral("y"), 0},
                                                         {QStringLiteral("w"), 440}, {QStringLiteral("h"), 250}}},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("endpointUrl"), server.endpointUrl()},
                                                           {QStringLiteral("publishingIntervalMs"), 50},
                                                           {QStringLiteral("samplingIntervalMs"), 50},
                                                           {QStringLiteral("autoConnect"), true},
                                                           {QStringLiteral("autoReconnect"), false}}}}};
            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{QJsonObject{
                     {QStringLiteral("name"), QStringLiteral("Mode")},
                     {QStringLiteral("staleAfterMs"), 250},
                     {QStringLiteral("binding"),
                      QJsonObject{{QStringLiteral("parseMode"), ParseMode::OpcUa},
                                  {QStringLiteral("sourceCardId"), QStringLiteral("ua1")},
                                  {QStringLiteral("opcua"),
                                   QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("ns=%1;s=Motor.Mode").arg(ns)},
                                               {QStringLiteral("dataType"), QStringLiteral("String")},
                                               {QStringLiteral("samplingMs"), 50}}}}}}}}};

            RuntimeSurface surface;
            surface.build(project);
            auto *ctx = surface.context();
            ctx->opcuaClient()->setPkiDirForTest(tempDir.filePath(QStringLiteral("pki")));
            ctx->setActive(true);

            QTRY_COMPARE_WITH_TIMEOUT(ctx->projectData()->sample(QStringLiteral("Mode")).quality, DataQuality::Current,
                                      6000);
            QCOMPARE(ctx->projectData()->sample(QStringLiteral("Mode")).value.toString(),
                     QStringLiteral("ConstantBatch"));

            QSignalSpy valuesSpy(ctx->projectData(), &ProjectData::valuesChanged);
            QTest::qWait(650);
            QCOMPARE(ctx->projectData()->sample(QStringLiteral("Mode")).quality, DataQuality::Current);
            QCOMPARE(valuesSpy.count(), 0);

            ctx->opcuaClient()->close(QStringLiteral("ua1"));
            QTRY_COMPARE_WITH_TIMEOUT(ctx->projectData()->sample(QStringLiteral("Mode")).quality, DataQuality::Old,
                                      4000);
            ctx->setActive(false);
            ctx->clear();
        }

        // 4. Dynamic setNeeds sampling interval update (250 -> 40 -> 250) modifies existing MonitoredItem cleanly.
        {
            QTemporaryDir tempDir;
            QVERIFY(tempDir.isValid());
            LocalOpcUaServer server(LocalOpcUaServer::Options{});
            QString srvErr;
            QVERIFY2(server.start(&srvErr), qPrintable(srvErr));
            const int ns = int(server.nsIndex());

            OpcUaClient client;
            client.setPkiDirForTest(tempDir.filePath(QStringLiteral("pki")));
            QSignalSpy sampleSpy(&client, &OpcUaClient::sampleReceived);
            QSignalSpy logSpy(&client, &OpcUaClient::logMessage);

            client.configure(QStringLiteral("mod1"),
                             QJsonObject{{QStringLiteral("endpointUrl"), server.endpointUrl()},
                                         {QStringLiteral("publishingIntervalMs"), 25},
                                         {QStringLiteral("samplingIntervalMs"), 250},
                                         {QStringLiteral("autoConnect"), false},
                                         {QStringLiteral("autoReconnect"), false}});

            OpcUa::Point pt;
            QVERIFY(OpcUa::parseNodeId(QStringLiteral("ns=%1;s=Motor.Speed").arg(ns), &pt.nodeId));
            pt.dataType = QStringLiteral("Int16");
            pt.samplingMs = 250;
            client.setNeeds({OpcUa::Need{QStringLiteral("mod1"), pt}});
            client.open(QStringLiteral("mod1"));

            QTRY_VERIFY_WITH_TIMEOUT(client.connected(QStringLiteral("mod1")), 6000);
            QTRY_VERIFY_WITH_TIMEOUT(!sampleSpy.isEmpty() &&
                                         sampleSpy.last().first().value<OpcUa::Sample>().value.toInt() == 1200,
                                     4000);

            // Tighten sampling interval to 40ms via setNeeds and confirm server update arrives cleanly without errors.
            pt.samplingMs = 40;
            client.setNeeds({OpcUa::Need{QStringLiteral("mod1"), pt}});
            QTest::qWait(80);
            sampleSpy.clear();
            server.execOnServerThread([ns](UA_Server *srv) {
                UA_Int16 nextSpeed = 1337;
                UA_Variant val;
                UA_Variant_setScalar(&val, &nextSpeed, &UA_TYPES[UA_TYPES_INT16]);
                UA_Server_writeValue(srv, UA_NODEID_STRING(UA_UInt16(ns), const_cast<char *>("Motor.Speed")), val);
            });
            QTRY_VERIFY_WITH_TIMEOUT(!sampleSpy.isEmpty() &&
                                         sampleSpy.last().first().value<OpcUa::Sample>().value.toInt() == 1337,
                                     3000);

            // Relax sampling interval back to 250ms and confirm another update arrives with zero modify failures.
            pt.samplingMs = 250;
            client.setNeeds({OpcUa::Need{QStringLiteral("mod1"), pt}});
            QTest::qWait(80);
            sampleSpy.clear();
            server.execOnServerThread([ns](UA_Server *srv) {
                UA_Int16 nextSpeed = 1444;
                UA_Variant val;
                UA_Variant_setScalar(&val, &nextSpeed, &UA_TYPES[UA_TYPES_INT16]);
                UA_Server_writeValue(srv, UA_NODEID_STRING(UA_UInt16(ns), const_cast<char *>("Motor.Speed")), val);
            });
            QTRY_VERIFY_WITH_TIMEOUT(!sampleSpy.isEmpty() &&
                                         sampleSpy.last().first().value<OpcUa::Sample>().value.toInt() == 1444,
                                     4000);

            for (const QList<QVariant> &entry : logSpy) {
                QVERIFY2(!entry.first().toString().contains(QStringLiteral("采样周期失败")),
                         qPrintable(entry.first().toString()));
            }
            client.close(QStringLiteral("mod1"));
            client.clear();
        }
    }
};

QTEST_MAIN(TestOpcUa)
#include "tst_opcua.moc"
