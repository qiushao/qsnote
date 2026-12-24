#pragma once

#include <QHash>
#include <QUrl>
#include <QVariantMap>
#include <QWidget>

class BookArchive;
class QQuickWidget;
class QWebEnginePage;
class QWebEngineView;
class QTreeWidget;
class QPdfBookmarkModel;
class QLineEdit;
class QListWidget;

class EbookReader : public QWidget {
    Q_OBJECT
public:
    static void registerBookScheme();
    EbookReader(const QString &path, QWidget *parent);
    ~EbookReader() override;
    const QString &filePath() const { return path_; }
    void showFind();
    void populateOutline(QTreeWidget *tree) const;
    void openOutlineTarget(const QVariant &target);
    int outlinePosition() const;
    int pageCount() const;
    void goToPage(int page);
    qreal zoomFactor() const;
    void changeZoom(bool increase);

    Q_INVOKABLE void savePdf(int page, double x, double y, double zoom, bool fitWidth);

signals:
    void viewChanged();
    void outlineChanged();

protected:
    void hideEvent(QHideEvent *event) override;

private:
    void savePosition();
    void buildArchiveView(const QVariantMap &state);
    void startSearch();
    void scanNext();
    void revealHit();
    QString findScript(int hit) const;
    QString path_;
    QString settingsKey_;
    QQuickWidget *pdf_ = nullptr;
    QPdfBookmarkModel *bookmarks_ = nullptr;
    BookArchive *archive_ = nullptr;
    QHash<QUrl, int> outlineTargets_;
    QHash<QUrl, int> chapterTargets_;
    QWebEngineView *web_ = nullptr;
    QWebEnginePage *scanner_ = nullptr;
    QLineEdit *query_ = nullptr;
    QListWidget *results_ = nullptr;
    QString search_;
    QString script_;
    int chapterIndex_ = 0;
    int generation_ = 0;
    int pendingHit_ = -1;
    QUrl hitUrl_;
    bool ready_ = false;
};
