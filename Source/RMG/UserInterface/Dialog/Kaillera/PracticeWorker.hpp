#pragma once

#include <QCoreApplication>
#include <QProcess>

// Conversion, live preview and search run in separate copies of RMG-K.
inline void configurePracticeWorker(QProcess& worker, bool growing)
{
    auto env = QProcessEnvironment::systemEnvironment();
    if (growing) env.insert("RMG_PRACTICE_GROWING", "1");
    else env.remove("RMG_PRACTICE_GROWING");
#ifdef Q_OS_LINUX
    // Without a session bus, both Qt and SDL can block for several seconds
    // trying to launch one over X11. These helpers need no desktop services.
    // An explicit, unavailable socket skips autolaunch in the child only.
    if (env.value("DBUS_SESSION_BUS_ADDRESS").isEmpty())
        env.insert("DBUS_SESSION_BUS_ADDRESS", "unix:path=/dev/null");
#endif
    worker.setProcessEnvironment(env);
    worker.setWorkingDirectory(QCoreApplication::applicationDirPath());
}
