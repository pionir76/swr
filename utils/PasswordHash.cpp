#include "PasswordHash.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QPasswordDigestor>
#include <QRandomGenerator>
#include <QStringList>

namespace Util {

// ~70 ms per hash on the i.MX6ULL. Login runs on the main thread, so this is
// kept well under the time a Modbus master or the web UI would notice.
static constexpr int  kIterations = 2000;
static constexpr int  kSaltBytes  = 16;
static constexpr int  kKeyBytes   = 32;
static const QLatin1String kScheme("pbkdf2-sha256");

static QByteArray derive(const QString &password, const QByteArray &salt, int iterations)
{
    return QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256,
                                              password.toUtf8(), salt, iterations, kKeyBytes);
}

// Compares every byte so the time taken does not depend on where they differ.
static bool sameBytes(const QByteArray &a, const QByteArray &b)
{
    if (a.size() != b.size())
        return false;
    unsigned char diff = 0;
    for (qsizetype i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

QString hashPassword(const QString &password)
{
    QByteArray salt(kSaltBytes, Qt::Uninitialized);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(salt.data()),
                                          kSaltBytes / sizeof(quint32));
    return QStringLiteral("%1$%2$%3$%4")
        .arg(kScheme)
        .arg(kIterations)
        .arg(QString::fromLatin1(salt.toHex()),
             QString::fromLatin1(derive(password, salt, kIterations).toHex()));
}

bool verifyPassword(const QString &password, const QString &stored, bool *needsUpgrade)
{
    if (needsUpgrade)
        *needsUpgrade = false;

    const QStringList parts = stored.split(QLatin1Char('$'));
    if (parts.size() == 4 && parts[0] == kScheme) {
        bool ok = false;
        const int iterations = parts[1].toInt(&ok);
        if (!ok || iterations < 1)
            return false;
        const QByteArray salt = QByteArray::fromHex(parts[2].toLatin1());
        const QByteArray key  = QByteArray::fromHex(parts[3].toLatin1());
        if (salt.isEmpty() || key.isEmpty())
            return false;
        if (!sameBytes(derive(password, salt, iterations), key))
            return false;
        if (needsUpgrade)
            *needsUpgrade = iterations != kIterations;
        return true;
    }

    // Legacy: hex SHA-256 of the password, no salt.
    const QByteArray legacy = QCryptographicHash::hash(password.toUtf8(),
                                                       QCryptographicHash::Sha256).toHex();
    if (!sameBytes(legacy, stored.toLatin1().toLower()))
        return false;
    if (needsUpgrade)
        *needsUpgrade = true;
    return true;
}

} // namespace Util
