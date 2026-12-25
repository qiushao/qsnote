#include "markdownparser.h"

#include <QThreadPool>

#include "markdownastwalker.h"

using namespace vte;
using namespace vte::md;

namespace {

constexpr int c_numOfSlots = 2;

QSharedPointer<MarkdownParseResult>
parseMarkdownImpl(const QSharedPointer<MarkdownParseConfig> &p_config,
                  const QAtomicInt *p_stop = nullptr) {
  QSharedPointer<MarkdownParseResult> result(new MarkdownParseResult(p_config));

  if (p_config->m_data.isEmpty()) {
    result->m_listStructure.m_valid = !p_config->m_fast;
    return result;
  }

  auto walkResult = walkAndConvert(p_config->m_data, p_config->m_numOfBlocks, p_config->m_offset, 0,
                                   p_config->m_fast, !p_config->m_fast);

  if (p_stop && p_stop->loadAcquire() == 1) {
    return result;
  }

  // Move walk results into parse result.
  result->m_blocksHighlights = std::move(walkResult.blocksHighlights);
  result->m_blockOverlays = std::move(walkResult.blockOverlays);
  if (!p_config->m_fast) {
    result->m_concealRanges = std::move(walkResult.concealRanges);
    result->m_livePreviewData = std::move(walkResult.livePreviewData);
    result->m_imageRegions = std::move(walkResult.imageRegions);
    result->m_headerRegions = std::move(walkResult.headerRegions);
    result->m_codeBlockRegions = std::move(walkResult.codeBlockRegions);
    result->m_inlineEquationRegions = std::move(walkResult.inlineEquationRegions);
    result->m_displayFormulaRegions = std::move(walkResult.displayFormulaRegions);
    result->m_hruleRegions = std::move(walkResult.hruleRegions);
    result->m_tableRegions = std::move(walkResult.tableRegions);
    result->m_tableHeaderRegions = std::move(walkResult.tableHeaderRegions);
    result->m_tableBorderRegions = std::move(walkResult.tableBorderRegions);
    result->m_foldingRegions = std::move(walkResult.foldingRegions);
    result->m_imageElements = std::move(walkResult.imageElements);
    result->m_codeElements = std::move(walkResult.codeElements);
    result->m_mathElements = std::move(walkResult.mathElements);
    result->m_tableElements = std::move(walkResult.tableElements);
    result->m_listStructure = std::move(walkResult.listStructure);
    result->m_headingElements = std::move(walkResult.headingElements);
  }

  return result;
}

} // namespace

MarkdownParseTask::MarkdownParseTask(int p_slot, quint64 p_generation,
                                     const QSharedPointer<MarkdownParseConfig> &p_config,
                                     const QSharedPointer<QAtomicInt> &p_stop)
    : m_slot(p_slot), m_generation(p_generation), m_config(p_config), m_stop(p_stop) {
  setAutoDelete(false);
}

void MarkdownParseTask::run() {
  QSharedPointer<MarkdownParseResult> result;
  if (!m_stop || m_stop->loadAcquire() == 0) {
    result = parseMarkdownImpl(m_config, m_stop.data());
    if (m_stop && m_stop->loadAcquire() == 1) {
      result.reset();
    }
  }

  emit finished(m_slot, m_generation, result);
  deleteLater();
}

MarkdownParser::MarkdownParser(QObject *p_parent) : QObject(p_parent) { init(); }

void MarkdownParser::init() {
  qRegisterMetaType<QSharedPointer<vte::md::MarkdownParseResult>>(
      "QSharedPointer<vte::md::MarkdownParseResult>");
  m_slots.resize(c_numOfSlots);
}

void MarkdownParser::clear() {
  m_pendingWork.reset();

  auto *pool = QThreadPool::globalInstance();
  for (auto &slot : m_slots) {
    if (slot.stopFlag) {
      slot.stopFlag->storeRelaxed(1);
    }
    if (slot.task && pool->tryTake(slot.task)) {
      delete slot.task;
    }
    slot.busy = false;
    slot.config.reset();
    slot.stopFlag.reset();
    slot.task.clear();
  }

  m_slots.clear();
}

MarkdownParser::~MarkdownParser() { clear(); }

bool MarkdownParser::isScheduled(TimeStamp p_timeStamp) const {
  if (m_pendingWork && m_pendingWork->m_timeStamp == p_timeStamp) {
    return true;
  }
  for (const auto &slot : m_slots) {
    if (slot.busy && slot.config && slot.config->m_timeStamp == p_timeStamp) {
      return true;
    }
  }
  return false;
}

void MarkdownParser::parseAsync(const QSharedPointer<MarkdownParseConfig> &p_config) {
  m_pendingWork = p_config;

  pickWorker();
}

QSharedPointer<MarkdownParseResult>
MarkdownParser::parse(const QSharedPointer<MarkdownParseConfig> &p_config) {
  return parseMarkdownImpl(p_config);
}

void MarkdownParser::handleTaskFinished(
    int p_slot, quint64 p_generation,
    const QSharedPointer<vte::md::MarkdownParseResult> &p_result) {
  if (p_slot < 0 || p_slot >= m_slots.size()) {
    return;
  }

  auto &slot = m_slots[p_slot];
  if (slot.generation != p_generation) {
    return;
  }

  const bool cancelled = slot.stopFlag && slot.stopFlag->loadAcquire() == 1;
  slot.busy = false;
  slot.config.reset();
  slot.stopFlag.reset();
  slot.task.clear();

  pickWorker();

  if (!cancelled && !p_result.isNull()) {
    emit parseResultReady(p_result);
  }
}

void MarkdownParser::pickWorker() {
  if (m_pendingWork.isNull()) {
    return;
  }

  for (int i = 0; i < m_slots.size(); ++i) {
    if (!m_slots[i].busy) {
      scheduleWork(i, m_pendingWork);
      m_pendingWork.reset();
      return;
    }
  }

  if (m_slots.isEmpty()) {
    return;
  }

  // Need to stop the worker with non-minimal timestamp.
  int idx = 0;
  TimeStamp minTS = m_slots[idx].config ? m_slots[idx].config->m_timeStamp : 0;

  if (m_slots.size() > 1) {
    const TimeStamp ts1 = m_slots[1].config ? m_slots[1].config->m_timeStamp : 0;
    if (ts1 > minTS) {
      idx = 1;
    }
  }

  auto &slot = m_slots[idx];
  if (slot.stopFlag) {
    slot.stopFlag->storeRelaxed(1);
  }
  if (slot.task && QThreadPool::globalInstance()->tryTake(slot.task)) {
    delete slot.task;
    slot.busy = false;
    slot.config.reset();
    slot.stopFlag.reset();
    slot.task.clear();
    scheduleWork(idx, m_pendingWork);
    m_pendingWork.reset();
  }
}

void MarkdownParser::scheduleWork(int p_slot, const QSharedPointer<MarkdownParseConfig> &p_config) {
  auto &slot = m_slots[p_slot];
  Q_ASSERT(!slot.busy);

  slot.busy = true;
  ++slot.generation;
  slot.config = p_config;
  slot.stopFlag = QSharedPointer<QAtomicInt>::create(0);

  auto *task = new MarkdownParseTask(p_slot, slot.generation, p_config, slot.stopFlag);
  slot.task = task;
  connect(task, &MarkdownParseTask::finished, this, &MarkdownParser::handleTaskFinished,
          Qt::QueuedConnection);
  QThreadPool::globalInstance()->start(task);
}

QVector<ElementRegion>
MarkdownParser::parseImageRegions(const QSharedPointer<MarkdownParseConfig> &p_config) {
  if (p_config->m_data.isEmpty()) {
    return {};
  }

  auto walkResult =
      walkAndConvert(p_config->m_data, p_config->m_numOfBlocks, p_config->m_offset, 0, false);
  return walkResult.imageRegions;
}

int MarkdownParser::getNumberOfStyles() { return 33; }
