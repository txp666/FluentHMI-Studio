#pragma once

#include "snap7.h"
#include <QtCore/QByteArray>
#include <QtNetwork/QTcpServer>

struct S7TestServer
{
    QByteArray db = QByteArray(512, '\0');
    S7Object native = Srv_Create();

    ~S7TestServer()
    {
        Srv_Stop(native);
        Srv_Destroy(&native);
    }

    bool start(int port)
    {
        word localPort = word(port);
        return Srv_SetParam(native, p_u16_LocalPort, &localPort) == 0 &&
               Srv_RegisterArea(native, srvAreaDB, 1, db.data(), int(db.size())) == 0 &&
               Srv_StartTo(native, "127.0.0.1") == 0;
    }

    static int freePort()
    {
        QTcpServer server;
        return server.listen(QHostAddress::LocalHost, 0) ? server.serverPort() : 0;
    }
};
