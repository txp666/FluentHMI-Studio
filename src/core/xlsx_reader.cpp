#include "core/xlsx_reader.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QXmlStreamReader>
#include <QtCore/QtEndian>

#include <algorithm>
#include <array>
#include <utility>

namespace fhmi::XlsxReader {
namespace {

constexpr qsizetype MaxExpanded = 64 * 1024 * 1024;
constexpr qsizetype MaxArchive = 2 * MaxExpanded;
constexpr qsizetype MaxSlots = 2 * 1024 * 1024; // Also bound the expansion of sparse rows and columns.

QString tr(const char *text) { return QCoreApplication::translate("fhmi", text); }

// RFC 1951 packs integer fields LSB first, but transmits each canonical Huffman code MSB first.
struct Bits
{
    QByteArrayView data;
    qsizetype position = 0;
    bool ok = true;

    int read(int count)
    {
        if (position + count > data.size() * 8) {
            ok = false;
            return 0;
        }
        int value = 0;
        for (int i = 0; i < count; ++i, ++position)
            value |= ((quint8(data[position / 8]) >> (position % 8)) & 1) << i;
        return value;
    }
};

struct Huffman
{
    std::array<int, 16> counts{};
    std::array<int, 288> symbols{};

    bool build(const QList<int> &lengths, bool allowSingle = true)
    {
        for (int length : lengths)
            if (length)
                ++counts[length];
        std::array<int, 16> offsets{};
        int free = 1;
        for (int n = 1; n <= 15; ++n) {
            free = 2 * free - counts[n];
            if (free < 0)
                return false;
            offsets[n] = offsets[n - 1] + counts[n - 1];
        }
        const int symbolCount = offsets[15] + counts[15];
        if (free && !(allowSingle && symbolCount == 1 && counts[1] == 1))
            return false;
        for (int symbol = 0; symbol < lengths.size(); ++symbol) {
            const int n = lengths[symbol];
            if (n)
                symbols[offsets[n]++] = symbol;
        }
        return true;
    }

    int decode(Bits &bits) const
    {
        int first = 0, index = 0, code = 0;
        for (int n = 1; n <= 15 && bits.ok; ++n) {
            code = (code << 1) | bits.read(1);
            if (code - first < counts[n])
                return symbols[index + code - first];
            index += counts[n];
            first = (first + counts[n]) << 1;
        }
        return -1;
    }
};

bool blockTrees(Bits &bits, int type, Huffman &literals, Huffman &distances)
{
    if (type == 1) {
        QList<int> lengths(288, 8);
        std::fill(lengths.begin() + 144, lengths.begin() + 256, 9);
        std::fill(lengths.begin() + 256, lengths.begin() + 280, 7);
        return literals.build(lengths) && distances.build(QList<int>(32, 5));
    }
    const int hlit = bits.read(5) + 257;
    const int hdist = bits.read(5) + 1;
    const int hclen = bits.read(4) + 4;
    if (hlit > 286)
        return false;
    constexpr int order[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    QList<int> lengths(19, 0);
    for (int i = 0; i < hclen; ++i)
        lengths[order[i]] = bits.read(3);
    Huffman codes;
    if (!codes.build(lengths, false))
        return false;
    lengths.clear();
    while (lengths.size() < hlit + hdist && bits.ok) {
        const int code = codes.decode(bits);
        if (code < 0 || (code == 16 && lengths.isEmpty()))
            return false;
        if (code < 16) {
            lengths.append(code);
            continue;
        }
        const int repeats = code == 16 ? 3 + bits.read(2) : code == 17 ? 3 + bits.read(3) : 11 + bits.read(7);
        if (lengths.size() + repeats > hlit + hdist)
            return false;
        const int length = code == 16 ? lengths.last() : 0;
        for (int i = 0; i < repeats; ++i)
            lengths.append(length);
    }
    if (!bits.ok || !lengths[256] || !literals.build(lengths.first(hlit)))
        return false;
    // An all-literal block may explicitly have no distance code.
    return (hdist == 1 && lengths.last() == 0) || distances.build(lengths.sliced(hlit));
}

bool inflateBlock(Bits &bits, int type, QByteArray &out, qsizetype limit)
{
    if (type == 0) {
        bits.position = (bits.position + 7) & ~qsizetype(7);
        const int len = bits.read(16);
        const int inverse = bits.read(16);
        const qsizetype start = bits.position / 8;
        if (!bits.ok || (len ^ inverse) != 0xffff || len > limit - out.size() || len > bits.data.size() - start)
            return false;
        out.append(bits.data.data() + start, len);
        bits.position += len * 8;
        return true;
    }
    Huffman literals, distances;
    if (type == 3 || !blockTrees(bits, type, literals, distances))
        return false;
    constexpr int lengths[] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                               31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    constexpr int bases[] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                             193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    while (bits.ok) {
        const int code = literals.decode(bits);
        if (code == 256)
            return bits.ok;
        if (code < 0 || code > 285 || out.size() >= limit)
            return false;
        if (code < 256) {
            out.append(char(code));
            continue;
        }
        const int length = lengths[code - 257] + bits.read(code == 285 ? 0 : std::max(0, (code - 261) / 4));
        const int symbol = distances.decode(bits);
        if (symbol < 0 || symbol >= 30)
            return false;
        const int distance = bases[symbol] + bits.read(std::max(0, symbol / 2 - 1));
        if (!bits.ok || distance > out.size() || length > limit - out.size())
            return false;
        // The copied run can overlap its source.
        for (int i = 0; i < length; ++i)
            out.append(out.at(out.size() - distance));
    }
    return false;
}

bool inflate(QByteArrayView input, QByteArray &out, qsizetype expected)
{
    Bits bits{input};
    out.reserve(expected);
    int last;
    do {
        last = bits.read(1);
        const int type = bits.read(2);
        if (!bits.ok || !inflateBlock(bits, type, out, expected))
            return false;
    } while (!last);
    return out.size() == expected && (bits.position + 7) / 8 == input.size();
}

quint32 crc32(QByteArrayView bytes)
{
    static const auto table = [] {
        std::array<quint32, 256> result{};
        for (quint32 i = 0; i < result.size(); ++i) {
            quint32 value = i;
            for (int j = 0; j < 8; ++j)
                value = (value >> 1) ^ ((value & 1) ? 0xedb88320u : 0u);
            result[i] = value;
        }
        return result;
    }();
    quint32 crc = 0xffffffffu;
    for (char c : bytes)
        crc = table[(crc ^ quint8(c)) & 255] ^ (crc >> 8);
    return ~crc;
}

class Archive
{
  public:
    explicit Archive(QByteArrayView bytes) : data(bytes) {}

    bool index()
    {
        if (data.size() > MaxArchive)
            return false;
        for (qsizetype end = data.size() - 22; end >= std::max(qsizetype(0), data.size() - 65557); --end) {
            if (u32(end) != 0x06054b50 || end + 22 + u16(end + 20) != data.size())
                continue;
            const int count = u16(end + 10);
            central = u32(end + 16);
            if (u32(end + 4) || u16(end + 8) != count || central + u32(end + 12) != end)
                return false;
            qsizetype pos = central;
            for (int i = 0; i < count; ++i) {
                if (end - pos < 46 || u32(pos) != 0x02014b50 || u16(pos + 34))
                    return false;
                const int nameSize = u16(pos + 28);
                const qsizetype next = pos + 46 + nameSize + u16(pos + 30) + u16(pos + 32);
                if (next > end)
                    return false;
                const auto name = data.sliced(pos + 46, nameSize).toByteArray();
                if (entries.contains(name))
                    return false;
                entries.insert(name, pos);
                pos = next;
            }
            return pos == end;
        }
        return false;
    }

    bool contains(const QByteArray &name) const { return entries.contains(name); }

    std::optional<QByteArray> read(const QByteArray &name)
    {
        const auto it = entries.constFind(name);
        if (it == entries.cend())
            return {};
        const auto pos = *it;
        const qsizetype local = u32(pos + 42);
        const int flags = u16(pos + 8), method = u16(pos + 10);
        const qsizetype packed = u32(pos + 20), size = u32(pos + 24);
        if (central - local < 30 || size > remaining || (flags & ~0x080e) || u32(local) != 0x04034b50 ||
            u16(local + 6) != flags || u16(local + 8) != method)
            return {};
        const auto nameLen = u16(local + 26);
        const auto start = local + 30 + nameLen + u16(local + 28);
        if (start > central || packed > central - start || data.sliced(local + 30, nameLen) != name)
            return {};
        if (!(flags & 8) && (u32(local + 14) != u32(pos + 16) || u32(local + 18) != packed || u32(local + 22) != size))
            return {};
        QByteArray out;
        const auto payload = data.sliced(start, packed);
        if (method == 0 && packed == size)
            out = payload.toByteArray();
        else if (method != 8 || !inflate(payload, out, size))
            return {};
        if (crc32(out) != u32(pos + 16))
            return {};
        remaining -= size;
        return out;
    }

  private:
    quint16 u16(qsizetype offset) const { return qFromLittleEndian<quint16>(data.data() + offset); }
    quint32 u32(qsizetype offset) const { return qFromLittleEndian<quint32>(data.data() + offset); }
    QByteArrayView data;
    QHash<QByteArray, qsizetype> entries;
    qsizetype central = 0;
    qsizetype remaining = MaxExpanded;
};

// Only the immediate <t> and the <r>/<t> runs contribute display text (phonetic annotations do not).
QString richText(QXmlStreamReader &xml)
{
    QString text;
    while (xml.readNextStartElement()) {
        if (xml.name() == u"t")
            text += xml.readElementText();
        else if (xml.name() == u"r") {
            while (xml.readNextStartElement()) {
                if (xml.name() == u"t")
                    text += xml.readElementText();
                else
                    xml.skipCurrentElement();
            }
        } else
            xml.skipCurrentElement();
    }
    return text;
}

template <class Visitor> bool readPart(Archive &zip, const QByteArray &path, QStringView root, Visitor visit)
{
    const auto data = zip.read(path);
    if (!data)
        return false;
    QXmlStreamReader xml(*data);
    while (!xml.atEnd() && !xml.isStartElement()) {
        if (xml.readNext() == QXmlStreamReader::DTD)
            return false;
    }
    if (xml.name() != root)
        return false;
    while (xml.readNextStartElement())
        if (!visit(xml))
            return false;
    while (!xml.atEnd())
        xml.readNext();
    return !xml.hasError();
}

int cellColumn(QStringView ref)
{
    int col = 0;
    qsizetype i = 0;
    for (; i < ref.size() && ref[i] >= u'A' && ref[i] <= u'Z'; ++i) {
        col = 26 * col + ref[i].unicode() - 'A' + 1;
        if (col > 16384) // XFD is the last Excel column.
            return -1;
    }
    bool ok = false;
    const int row = ref.sliced(i).toInt(&ok);
    return ok && row > 0 && row <= 1048576 ? col - 1 : -1;
}

bool readRow(QXmlStreamReader &xml, const QStringList &strings, XlsxSheet &sheet, qsizetype &budget)
{
    const auto rowRef = xml.attributes().value(u"r");
    const qsizetype row = rowRef.isEmpty() ? sheet.rows.size() + 1 : rowRef.toInt();
    const auto added = row - sheet.rows.size();
    if (added <= 0 || row > 1048576 || added > budget)
        return false;
    sheet.rows.resize(row);
    budget -= added;
    auto &cells = sheet.rows.last();
    while (xml.readNextStartElement()) {
        if (xml.name() != u"c") {
            xml.skipCurrentElement();
            continue;
        }
        const auto ref = xml.attributes().value(u"r");
        const qsizetype col = ref.isEmpty() ? cells.size() : cellColumn(ref);
        if (col < 0 || col >= 16384)
            return false;
        if (col >= cells.size()) {
            const auto extra = col + 1 - cells.size();
            if (extra > budget)
                return false;
            budget -= extra;
            cells.resize(col + 1);
        }
        const auto type = xml.attributes().value(u"t").toString();
        QString value;
        while (xml.readNextStartElement()) {
            if (xml.name() == u"is")
                value = richText(xml);
            else if (xml.name() == u"v")
                value = xml.readElementText();
            else
                xml.skipCurrentElement();
        }
        if (type == u"s" && !value.isEmpty()) {
            bool ok = false;
            const int index = value.toInt(&ok);
            if (!ok || index < 0 || index >= strings.size())
                return false;
            value = strings[index];
        } else if (type == u"b" && !value.isEmpty()) {
            if (value == u"1" || value == u"true")
                value = QStringLiteral("TRUE");
            else if (value == u"0" || value == u"false")
                value = QStringLiteral("FALSE");
            else
                return false;
        }
        cells[col] = value;
    }
    return true;
}

} // namespace

std::optional<QList<XlsxSheet>> parse(const QByteArray &bytes, QString *error)
{
    const auto fail = [&](const QString &message) -> std::optional<QList<XlsxSheet>> {
        if (error)
            *error = message;
        return {};
    };
    Archive zip(bytes);
    if (!zip.index())
        return fail(tr("无效或过大的 XLSX 压缩包"));
    QHash<QString, QByteArray> targets;
    if (!readPart(zip, "xl/_rels/workbook.xml.rels", u"Relationships", [&](QXmlStreamReader &xml) {
            const auto attrs = xml.attributes();
            if (xml.name() == u"Relationship" && attrs.value(u"TargetMode") != u"External") {
                const auto target = attrs.value(u"Target").toString();
                const auto path =
                    QDir::cleanPath(target.startsWith(u'/') ? target.mid(1) : QStringLiteral("xl/") + target);
                targets.insert(attrs.value(u"Id").toString(), path.toUtf8());
            }
            xml.skipCurrentElement();
            return true;
        }))
        return fail(tr("无法读取 XLSX 工作簿关系"));

    QList<QPair<QString, QByteArray>> sheets;
    if (!readPart(zip, "xl/workbook.xml", u"workbook",
                  [&](QXmlStreamReader &xml) {
                      if (xml.name() == u"sheets") {
                          while (xml.readNextStartElement()) {
                              if (xml.name() == u"sheet") {
                                  const auto attrs = xml.attributes();
                                  QString id;
                                  for (const auto &attr : attrs)
                                      if (attr.name() == u"id")
                                          id = attr.value().toString();
                                  if (!targets.contains(id))
                                      return false;
                                  sheets.append({attrs.value(u"name").toString(), targets.value(id)});
                              }
                              xml.skipCurrentElement();
                          }
                      } else
                          xml.skipCurrentElement();
                      return true;
                  }) ||
        sheets.isEmpty())
        return fail(tr("无法读取 XLSX 工作表目录"));

    QStringList strings;
    qsizetype budget = MaxSlots;
    if (zip.contains("xl/sharedStrings.xml") &&
        !readPart(zip, "xl/sharedStrings.xml", u"sst", [&](QXmlStreamReader &xml) {
            if (xml.name() == u"si") {
                if (!budget)
                    return false;
                --budget;
                strings.append(richText(xml));
            } else
                xml.skipCurrentElement();
            return true;
        }))
        return fail(tr("无法读取 XLSX 共享字符串"));
    QList<XlsxSheet> result;
    for (const auto &[name, path] : sheets) {
        XlsxSheet sheet{name, {}};
        if (!readPart(zip, path, u"worksheet", [&](QXmlStreamReader &xml) {
                if (xml.name() == u"sheetData") {
                    while (xml.readNextStartElement()) {
                        if (xml.name() == u"row") {
                            if (!readRow(xml, strings, sheet, budget))
                                return false;
                        } else
                            xml.skipCurrentElement();
                    }
                } else
                    xml.skipCurrentElement();
                return true;
            }))
            return fail(tr("无法读取 XLSX 工作表 %1").arg(name));
        result.append(std::move(sheet));
    }
    return result;
}

std::optional<QList<XlsxSheet>> load(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > MaxArchive) {
        if (error)
            *error = tr("无法读取 XLSX 文件 %1").arg(path);
        return {};
    }
    return parse(file.read(MaxArchive + 1), error);
}
} // namespace fhmi::XlsxReader
