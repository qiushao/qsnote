#pragma once

#include <QHash>
#include <QList>
#include <QUrl>
#include <QVariantMap>
#include <QWidget>

class BookArchive;
class LiteHtmlWidget;
class QQuickWidget;
class QTreeWidget;
class QPdfBookmarkModel;
class QLineEdit;
class QListWidget;

class EbookReader : public QWidget {
    Q_OBJECT
public:
    EbookReader(const QString &path, QWidget *parent);
    ~EbookReader() override;
    [[nodiscard]] const QString &filePath() const { return path_; }
    void showFind();
    void populateOutline(QTreeWidget *tree) const;
    void openOutlineTarget(const QVariant &target);
    [[nodiscard]] int outlinePosition() const;
    [[nodiscard]] int pageCount() const;
    void goToPage(int page);
    [[nodiscard]] qreal zoomFactor() const;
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
    void scanBatch();
    void revealHit();
    QString path_;
    QString settingsKey_;
    QQuickWidget *pdf_ = nullptr;
    QPdfBookmarkModel *bookmarks_ = nullptr;
    BookArchive *archive_ = nullptr;
    QHash<QUrl, int> outlineTargets_;
    QHash<QUrl, int> chapterTargets_;
    LiteHtmlWidget *view_ = nullptr;
    QWidget *searchBar_ = nullptr;
    QLineEdit *query_ = nullptr;
    QListWidget *results_ = nullptr;
    QString search_;
    QList<QUrl> searchChapters_;
    int chapterIndex_ = 0;
    int generation_ = 0;
    int pendingHit_ = -1;
    QUrl hitUrl_;
    bool ready_ = false;
};
