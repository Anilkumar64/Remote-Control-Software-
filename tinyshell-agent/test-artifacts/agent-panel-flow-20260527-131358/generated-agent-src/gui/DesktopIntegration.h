#pragma once

#include <QDir>
#include <QFile>

namespace tsh::desktop {

inline void ensureRuntimeDirEnv() {
  if (qEnvironmentVariableIsSet("XDG_RUNTIME_DIR") &&
      !qEnvironmentVariable("XDG_RUNTIME_DIR").trimmed().isEmpty())
    return;

  const QString user =
      qEnvironmentVariable("USER", QStringLiteral("root")).trimmed();
  const QString dir = QStringLiteral("/tmp/runtime-%1")
                          .arg(user.isEmpty() ? QStringLiteral("root") : user);
  QDir().mkpath(dir);
  QFile::setPermissions(dir, QFileDevice::ReadOwner |
                                 QFileDevice::WriteOwner |
                                 QFileDevice::ExeOwner);
  qputenv("XDG_RUNTIME_DIR", QFile::encodeName(dir));
}

} // namespace tsh::desktop
