#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

namespace DataCollection {
namespace Comm {
namespace PcLink {

//---------------------------------------------------------------------------//
// Samwontech PC-Link frames, shared by RS-485 and TCP.
//
//   Request : STX  STN(2 dec)  CMD ...           [SUM(2 hex)]  CR LF
//   Reply   : STX  STN(2 dec)  CMD,OK[,XXXX...]  [SUM(2 hex)]  CR LF
//   Error   : STX  STN(2 dec)  CMD,NG,EE         [SUM(2 hex)]  CR LF
//
//   RSD (sequential read) : STN RSD,CNT(2 dec),ADDR(4 dec)
//   WSD (sequential write): STN WSD,CNT(2 dec),ADDR(4 dec),XXXX,...
//
// PC-Link SUM adds SUM: the low byte of the sum of every byte between STX
// and SUM, as two upper-case hex digits. Plain PC-Link has no SUM.
//---------------------------------------------------------------------------//

constexpr int kMaxFrameBytes = 1024;   // an RSD reply with 64 words is ~330 bytes

QString protocolName(bool withSum);    // "PCLink" or "PCLink SUM", for error text

QByteArray buildReadFrame(int station, int address, int count, bool withSum);
QByteArray buildWriteFrame(int station, int address, const QVector<quint16> &values, bool withSum);

// Takes the first whole frame (STX ... CR LF) from this station out of
// buffer. Bytes before it, and frames from other stations, are dropped.
bool takeFrame(QByteArray &buffer, int station, QByteArray &frame);

// error is set when the frame is bad or the device answered NG.
bool parseReadReply(const QByteArray &frame, int count, bool withSum,
                    QVector<quint16> &out, QString &error);
bool parseWriteReply(const QByteArray &frame, bool withSum, QString &error);

} // namespace PcLink
} // namespace Comm
} // namespace DataCollection
