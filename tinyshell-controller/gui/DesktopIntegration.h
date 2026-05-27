#pragma once

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QUrl>

#ifdef Q_OS_UNIX
#include <pwd.h>
#include <unistd.h>
#endif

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

inline bool openLocalFolder(const QString &dir) {
  const QString path = QFileInfo(dir).absoluteFilePath();

#ifdef Q_OS_UNIX
  if (geteuid() == 0) {
    const QString sudoUser =
        QString::fromLocal8Bit(qgetenv("SUDO_USER")).trimmed();
    if (!sudoUser.isEmpty() && sudoUser != QStringLiteral("root")) {
      QStringList args{QStringLiteral("-H"), QStringLiteral("-u"), sudoUser,
                       QStringLiteral("xdg-open"), path};
      if (QProcess::startDetached(QStringLiteral("sudo"), args))
        return true;
    }
  }
#endif

  return QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

} // namespace tsh::desktop
