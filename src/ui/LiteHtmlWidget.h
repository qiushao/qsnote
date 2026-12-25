#pragma once

#include <QAbstractScrollArea>
#include <QColor>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QList>
#include <QRectF>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <litehtml.h>
#include <memory>

class BookArchive;
class QSvgRenderer;

class LiteHtmlWidget : public QAbstractScrollArea, private litehtml::document_container {
    Q_OBJECT
public:
    explicit LiteHtmlWidget(const BookArchive *archive, QWidget *parent = nullptr);
    ~LiteHtmlWidget() override;

    void loadUrl(const QUrl &url);
    [[nodiscard]] QUrl url() const { return currentUrl_; }
    [[nodiscard]] qreal zoomFactor() const { return zoomFactor_; }
    void setZoomFactor(qreal zoom);
    [[nodiscard]] qreal scrollY() const;
    void setScrollY(qreal y);
    void highlightSearchHit(const QString &query, int occurrence);
    void clearSearchHighlight();

    // Inspection helpers for reader testing and accessibility.
    [[nodiscard]] QString pageTitle() const { return title_; }
    [[nodiscard]] QString firstElementText(const QString &selector) const;
    [[nodiscard]] QList<QUrl> linkUrls() const;
    [[nodiscard]] QList<QSize> imageNaturalSizes() const;
    [[nodiscard]] QList<QRectF> imageDisplayRects() const;
    [[nodiscard]] QList<QRectF> elementRects(const QString &selector) const;
    [[nodiscard]] QColor elementBackground(const QString &selector) const;
    [[nodiscard]] QPair<int, int> firstTableShape() const;
    bool activateLink(int index);

signals:
    void urlChanged(const QUrl &url);
    void loadFinished(bool ok);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    struct FontEntry {
        QFont font;
        int decorationLine = litehtml::text_decoration_line_none;
        litehtml::web_color decorationColor = litehtml::web_color::current_color;
    };

    // litehtml::document_container overrides
    litehtml::uint_ptr create_font(const litehtml::font_description &descr, const litehtml::document *doc, litehtml::font_metrics *fm) override;
    void delete_font(litehtml::uint_ptr hFont) override;
    litehtml::pixel_t text_width(const char *text, litehtml::uint_ptr hFont) override;
    void draw_text(litehtml::uint_ptr hdc, const char *text, litehtml::uint_ptr hFont, litehtml::web_color color, const litehtml::position &pos) override;
    litehtml::pixel_t pt_to_px(float pt) const override;
    litehtml::pixel_t get_default_font_size() const override;
    const char *get_default_font_name() const override;
    void draw_list_marker(litehtml::uint_ptr hdc, const litehtml::list_marker &marker) override;
    void load_image(const char *src, const char *baseurl, bool redraw_on_ready) override;
    void get_image_size(const char *src, const char *baseurl, litehtml::size &sz) override;
    void draw_image(litehtml::uint_ptr hdc, const litehtml::background_layer &layer, const std::string &url, const std::string &base_url) override;
    void draw_solid_fill(litehtml::uint_ptr hdc, const litehtml::background_layer &layer, const litehtml::web_color &color) override;
    void draw_linear_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer &layer, const litehtml::background_layer::linear_gradient &gradient) override;
    void draw_radial_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer &layer, const litehtml::background_layer::radial_gradient &gradient) override;
    void draw_conic_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer &layer, const litehtml::background_layer::conic_gradient &gradient) override;
    void draw_borders(litehtml::uint_ptr hdc, const litehtml::borders &borders, const litehtml::position &draw_pos, bool root) override;
    void set_caption(const char *caption) override;
    void set_base_url(const char *base_url) override;
    void link(const std::shared_ptr<litehtml::document> &doc, const litehtml::element::ptr &el) override;
    void on_anchor_click(const char *url, const litehtml::element::ptr &el) override;
    void on_mouse_event(const litehtml::element::ptr &el, litehtml::mouse_event event) override;
    void set_cursor(const char *cursor) override;
    void transform_text(litehtml::string &text, litehtml::text_transform tt) override;
    void import_css(litehtml::string &text, const litehtml::string &url, litehtml::string &baseurl) override;
    void set_clip(const litehtml::position &pos, const litehtml::border_radiuses &bdr_radius) override;
    void del_clip() override;
    void get_viewport(litehtml::position &viewport) const override;
    litehtml::element::ptr create_element(const char *tag_name, const litehtml::string_map &attributes,
                                          const std::shared_ptr<litehtml::document> &doc) override;
    void get_media_features(litehtml::media_features &media) const override;
    void get_language(litehtml::string &language, litehtml::string &culture) const override;
    void split_text(const char *text, const std::function<void(const char *)> &on_word,
                    const std::function<void(const char *)> &on_space) override;

    [[nodiscard]] QUrl resolveResourceUrl(const char *src, const char *baseurl) const;
    void ensureResourceLoaded(const QUrl &url);
    void relayout();
    void scrollToFragment(const QString &fragment);
    void recomputeSearchHighlights();

    const BookArchive *archive_ = nullptr;
    std::shared_ptr<litehtml::document> document_;
    QUrl currentUrl_;
    QUrl baseUrl_;
    QString title_;
    QByteArray defaultFontName_;
    qreal zoomFactor_ = 1.0;
    QHash<QString, QImage> imageCache_;
    QHash<QString, std::shared_ptr<QSvgRenderer>> svgCache_;
    QList<QPainter *> painterStack_;
    QString highlightQuery_;
    int highlightOccurrence_ = -1;
    QTimer resizeTimer_;
    int lastLayoutWidth_ = -1;
    bool pendingRelayout_ = false;
    QList<QRectF> highlightRects_;
};
