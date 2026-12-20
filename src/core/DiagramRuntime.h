#ifndef QSNOTE_DIAGRAMRUNTIME_H
#define QSNOTE_DIAGRAMRUNTIME_H

#include <QProcessEnvironment>
#include <QStringList>
#include <functional>

class QObject;

namespace DiagramRuntime {
struct Command {
    QString executable;
    QStringList arguments;
    QString error;
};

Command plantUml();
QString graphviz();
QProcessEnvironment environment();
void ensureAvailable(bool requirePlantUml, bool requireGraphviz, QObject *context, const std::function<void(const QString &error)> &callback);
}

#endif
