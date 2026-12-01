// Run in an isolated world on both the indexing page and the visible page.
// Chromium's find walks rendered text and can select a phrase across inline tags.
(function (query, occurrence) {
    const selection = getSelection();
    selection.removeAllRanges();
    selection.collapse(document.body, 0);
    const hits = [];
    while (window.find(query, false, false, false, false, false, false)) {
        const range = selection.getRangeAt(0);
        if (hits.length === occurrence) {
            const rect = range.getBoundingClientRect();
            window.scrollBy(0, rect.top - innerHeight / 3);
            return true;
        }
        const before = range.startContainer.textContent.slice(Math.max(0, range.startOffset - 32), range.startOffset);
        const after = range.endContainer.textContent.slice(range.endOffset, range.endOffset + 32);
        hits.push(before + range.toString() + after);
    }
    return hits;
})
