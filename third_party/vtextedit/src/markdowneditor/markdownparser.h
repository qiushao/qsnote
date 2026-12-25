#ifndef MARKDOWNPARSER_H
#define MARKDOWNPARSER_H

#include <QObject>

#include <QAtomicInt>
#include <QHash>
#include <QPointer>
#include <QRunnable>
#include <QSharedPointer>
#include <QVector>

#include <vtextedit/global.h>

#include <vtextedit/markdownhighlighterdata.h>

#include "markdownastwalker.h"

namespace vte {
namespace md {
struct MarkdownParseConfig {
  TimeStamp m_timeStamp = 0;

  QByteArray m_data;

  int m_numOfBlocks = 0;

  // Offset of m_data in the document.
  int m_offset = 0;

  int m_extensions = 0;

  // Fast parse.
  bool m_fast = false;

  QString toString() const {
    return QStringLiteral("MarkdownParseConfig ts %1 data %2 blocks %3")
        .arg(m_timeStamp)
        .arg(m_data.size())
        .arg(m_numOfBlocks);
  }
};

struct MarkdownParseResult {
  MarkdownParseResult(const QSharedPointer<MarkdownParseConfig> &p_config)
      : m_timeStamp(p_config->m_timeStamp), m_numOfBlocks(p_config->m_numOfBlocks),
        m_offset(p_config->m_offset) {}

  ~MarkdownParseResult() = default;

  bool operator<(const MarkdownParseResult &p_other) const {
    return m_timeStamp < p_other.m_timeStamp;
  }

  QString toString() const { return QStringLiteral("MarkdownParseResult ts %1").arg(m_timeStamp); }

  bool isEmpty() const { return m_blocksHighlights.isEmpty(); }

  TimeStamp m_timeStamp = 0;

  int m_numOfBlocks = 0;

  int m_offset = 0;

  QVector<QVector<HLUnit>> m_blocksHighlights;

  // Foreground overlays, keyed only by global block numbers with overlays.
  QHash<int, QVector<HLUnitStyle>> m_blockOverlays;

  // All image link regions.
  QVector<ElementRegion> m_imageRegions;

  QVector<ConcealRange> m_concealRanges;
  LivePreviewData m_livePreviewData;

  // All header regions.
  // Sorted by start position.
  QVector<ElementRegion> m_headerRegions;

  // Fenced code block regions.
  // Ordered by start position in ascending order.
  QMap<int, ElementRegion> m_codeBlockRegions;

  // All $ $ inline equation regions.
  QVector<ElementRegion> m_inlineEquationRegions;

  // All $$ $$ display formula regions.
  // Sorted by start position.
  QVector<ElementRegion> m_displayFormulaRegions;

  // HRule regions.
  QVector<ElementRegion> m_hruleRegions;

  // All table regions.
  // Sorted by start position.
  QVector<ElementRegion> m_tableRegions;

  // All table header regions.
  QVector<ElementRegion> m_tableHeaderRegions;

  // All table border regions.
  QVector<ElementRegion> m_tableBorderRegions;

  // Folding regions (headings, code blocks, blockquotes, etc.).
  QVector<FoldingRegion> m_foldingRegions;

  // Typed element data for interactive previews.
  // Sorted by start position ascendingly.
  QVector<ImageElement> m_imageElements;
  QVector<CodeElement> m_codeElements;
  QVector<MathElement> m_mathElements;
  QVector<TableElement> m_tableElements;
  ListStructure m_listStructure;

  // Headings with their AST-derived title and anchor text.
  // Sorted by start position ascendingly.
  QVector<HeadingInfo> m_headingElements;
};

class MarkdownParseTask : public QObject, public QRunnable {
  Q_OBJECT
public:
  MarkdownParseTask(int p_slot, quint64 p_generation,
                    const QSharedPointer<MarkdownParseConfig> &p_config,
                    const QSharedPointer<QAtomicInt> &p_stop);

  void run() Q_DECL_OVERRIDE;

signals:
  void finished(int p_slot, quint64 p_generation,
                const QSharedPointer<vte::md::MarkdownParseResult> &p_result);

private:
  int m_slot = 0;
  quint64 m_generation = 0;
  QSharedPointer<MarkdownParseConfig> m_config;
  QSharedPointer<QAtomicInt> m_stop;
};

class MarkdownParser : public QObject {
  Q_OBJECT
public:
  explicit MarkdownParser(QObject *p_parent = nullptr);

  ~MarkdownParser();

  QSharedPointer<MarkdownParseResult> parse(const QSharedPointer<MarkdownParseConfig> &p_config);

  bool isScheduled(TimeStamp p_timeStamp) const;

  void parseAsync(const QSharedPointer<MarkdownParseConfig> &p_config);

  static QVector<ElementRegion>
  parseImageRegions(const QSharedPointer<MarkdownParseConfig> &p_config);

  static int getNumberOfStyles();

signals:
  void parseResultReady(const QSharedPointer<MarkdownParseResult> &p_result);

private slots:
  void handleTaskFinished(int p_slot, quint64 p_generation,
                          const QSharedPointer<vte::md::MarkdownParseResult> &p_result);

private:
  struct Slot {
    bool busy = false;
    quint64 generation = 0;
    QSharedPointer<MarkdownParseConfig> config;
    QSharedPointer<QAtomicInt> stopFlag;
    QPointer<MarkdownParseTask> task;
  };

  void init();

  void clear();

  void pickWorker();

  void scheduleWork(int p_slot, const QSharedPointer<MarkdownParseConfig> &p_config);

  QVector<Slot> m_slots;

  QSharedPointer<MarkdownParseConfig> m_pendingWork;
};

} // namespace md
} // namespace vte

Q_DECLARE_METATYPE(QSharedPointer<vte::md::MarkdownParseResult>)

#endif // MARKDOWNPARSER_H
