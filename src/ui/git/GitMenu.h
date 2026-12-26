#pragma once

#include <QStringList>
#include <functional>

class QAbstractScrollArea;
class QMenu;
class QWidget;

namespace GitMenu {
void addTree(QMenu *menu, QWidget *parent, const QStringList &paths, const std::function<bool()> &save);
void addEditor(QMenu *menu, QAbstractScrollArea *editor, const QString &path, int lineOffset,
               const std::function<QString()> &unsavedText, const std::function<bool()> &save);
} // namespace GitMenu
