#pragma once

#include <QString>

namespace Util {

//--------------------------------------------------------------------//
// Stored password hashes.
//
//   pbkdf2-sha256$<iterations>$<salt hex>$<key hex>   (current)
//   <64 hex chars>                                    (legacy: unsalted SHA-256)
//
// Legacy hashes are still accepted; verifyPassword() reports them so the
// caller can store a current hash after a successful login. A backup can
// carry either form.
//--------------------------------------------------------------------//
QString hashPassword(const QString &password);

// needsUpgrade (optional) is set when the password matched a legacy hash
// or one made with another iteration count than hashPassword() uses now.
bool verifyPassword(const QString &password, const QString &stored, bool *needsUpgrade = nullptr);

} // namespace Util
