#include "PcLinkFrame.h"

namespace DataCollection {
namespace Comm {
namespace PcLink {

namespace {

QByteArray decimal(int value, int width)
{
    return QByteArray::number(value).rightJustified(width, '0');
}

QByteArray sumOf(const QByteArray &body)
{
    quint8 sum = 0;
    for (const char b : body)
        sum += static_cast<quint8>(b);
    return QByteArray::number(sum, 16).rightJustified(2, '0').toUpper();
}

QByteArray wrap(const QByteArray &body, bool withSum)
{
    QByteArray frame;
    frame.reserve(body.size() + 5);
    frame += '\x02';
    frame += body;
    if (withSum)
        frame += sumOf(body);
    frame += "\r\n";
    return frame;
}

//-----------------------------------------------------------//
// Checks STX, CR LF and SUM, and gives the text between the
// station number and SUM: "RSD,OK,0001,..." or "RSD,NG,02".
//-----------------------------------------------------------//
bool unwrap(const QByteArray &frame, bool withSum, QByteArray &content, QString &error)
{
    const int tail = withSum ? 4 : 2;   // [SUM] CR LF
    if (frame.size() < 3 + tail || frame.at(0) != '\x02' || !frame.endsWith("\r\n")) {
        error = QStringLiteral("%1: malformed reply").arg(protocolName(withSum));
        return false;
    }
    if (withSum) {
        const QByteArray body = frame.mid(1, frame.size() - 1 - tail);
        if (sumOf(body) != frame.mid(frame.size() - 4, 2).toUpper()) {
            error = QStringLiteral("%1: checksum mismatch in reply").arg(protocolName(withSum));
            return false;
        }
    }
    content = frame.mid(3, frame.size() - 3 - tail);
    return true;
}

// "CMD,OK..." passes; "CMD,NG,EE" (or "NG,EE") sets the error.
bool checkStatus(const QByteArray &content, const QByteArray &cmd, bool withSum, QString &error)
{
    const QString name = protocolName(withSum);
    QByteArray rest;
    if (content.startsWith(cmd + ",NG"))
        rest = content.mid(cmd.size() + 3);
    else if (content.startsWith("NG"))
        rest = content.mid(2);
    else if (content.startsWith(cmd + ",OK"))
        return true;
    else {
        error = QStringLiteral("%1: unexpected reply to %2: %3")
                    .arg(name, QString::fromLatin1(cmd), QString::fromLatin1(content.left(16)));
        return false;
    }
    if (rest.startsWith(','))
        rest = rest.mid(1);
    error = QStringLiteral("%1: device returned NG to %2 (error code %3)")
                .arg(name, QString::fromLatin1(cmd), QString::fromLatin1(rest.left(4)));
    return false;
}

} // namespace

QString protocolName(bool withSum)
{
    return withSum ? QStringLiteral("PCLink SUM") : QStringLiteral("PCLink");
}

QByteArray buildReadFrame(int station, int address, int count, bool withSum)
{
    return wrap(decimal(station, 2) + "RSD," + decimal(count, 2) + ',' + decimal(address, 4), withSum);
}

QByteArray buildWriteFrame(int station, int address, const QVector<quint16> &values, bool withSum)
{
    QByteArray body = decimal(station, 2) + "WSD," + decimal(values.size(), 2) + ',' + decimal(address, 4);
    for (const quint16 v : values)
        body += ',' + QByteArray::number(v, 16).rightJustified(4, '0').toUpper();
    return wrap(body, withSum);
}

bool takeFrame(QByteArray &buffer, int station, QByteArray &frame)
{
    const QByteArray stn = decimal(station, 2);
    int end;
    while ((end = buffer.indexOf("\r\n")) >= 0) {
        const int stx = buffer.lastIndexOf('\x02', end);
        const QByteArray candidate = stx >= 0 ? buffer.mid(stx, end + 2 - stx) : QByteArray();
        buffer.remove(0, end + 2);
        if (candidate.size() >= 3 && candidate.mid(1, 2) == stn) {
            frame = candidate;
            return true;
        }
    }
    return false;
}

bool parseReadReply(const QByteArray &frame, int count, bool withSum,
                    QVector<quint16> &out, QString &error)
{
    const QString name = protocolName(withSum);
    QByteArray content;
    if (!unwrap(frame, withSum, content, error) || !checkStatus(content, "RSD", withSum, error))
        return false;

    // "RSD,OK" then ",XXXX" per word
    const int need = 6 + count * 5;
    if (content.size() < need) {
        error = QStringLiteral("%1: RSD reply too short (%2 words expected)").arg(name).arg(count);
        return false;
    }
    out.clear();
    out.reserve(count);
    for (int i = 0, pos = 6; i < count; ++i, pos += 5) {
        bool ok = false;
        const quint16 v = content.mid(pos + 1, 4).toUShort(&ok, 16);
        if (content.at(pos) != ',' || !ok) {
            error = QStringLiteral("%1: bad value %2 in RSD reply").arg(name).arg(i + 1);
            return false;
        }
        out.append(v);
    }
    return true;
}

bool parseWriteReply(const QByteArray &frame, bool withSum, QString &error)
{
    QByteArray content;
    return unwrap(frame, withSum, content, error) && checkStatus(content, "WSD", withSum, error);
}

} // namespace PcLink
} // namespace Comm
} // namespace DataCollection
