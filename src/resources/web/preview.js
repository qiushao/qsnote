'use strict';

(() => {
    const content = document.getElementById('content');
    const markmaps = new Map();
    let images = new Map();
    let diagrams = new Map();
    let diagramWidth = 0;
    let bridge;
    let revision = -1;
    let requestedRevision = -1;
    let lineCount = 1;
    let pending = null;
    let resetPending = false;
    let rendering = false;
    let requestedLine = null;
    let requestedLineCentered = false;
    let anchoredLine = null;
    let anchoredCentered = false;
    let ignoreScroll = false;
    let scrollIgnoreToken = 0;
    let userScrollDirty = false;
    let collapsedSections = new Set();
    let findNodes = [];
    // Source positions are in document coordinates and survive ordinary scrolling.
    let sourcePoints = null;
    function invalidatePoints() {
        sourcePoints = null;
    }
    function clearAnchor() {
        anchoredLine = null;
        anchoredCentered = false;
    }
    function onLayoutChanged() {
        invalidatePoints();
        if (!rendering && anchoredLine !== null && revision === requestedRevision) {
            scrollToLine(anchoredLine, false, anchoredCentered);
        }
    }
    const folding = new HeadingFolding(content, () => {
        clearAnchor();
        invalidatePoints();
    });
    new ResizeObserver(onLayoutChanged).observe(content);
    window.addEventListener('resize', onLayoutChanged);
    content.addEventListener('load', onLayoutChanged, true);
    content.addEventListener('toggle', () => {
        clearAnchor();
        invalidatePoints();
    }, true);
    document.fonts.addEventListener('loadingdone', onLayoutChanged);
    document.addEventListener('visibilitychange', () => {
        if (document.visibilityState === 'visible') onLayoutChanged();
    });
    for (const type of ['wheel', 'pointerdown', 'touchstart', 'keydown']) {
        window.addEventListener(type, clearAnchor, {passive: true});
    }
    function foldedHeadings() {
        return new Set([...content.querySelectorAll('.vx-heading-fold-toggle[aria-expanded="false"]')]
            .map(button => button.parentElement.id));
    }
    function decorateHeadings(collapsed = new Set()) {
        invalidatePoints();
        folding.refresh();
        content.querySelectorAll('.vx-heading-fold-toggle').forEach(button => {
            button.tabIndex = 0;
            if (collapsed.has(button.parentElement.id)) {
                folding.setExpanded(button, document.getElementById(button.getAttribute('aria-controls')), false);
            }
        });
    }
    function expandAll(expanded = true) {
        clearAnchor();
        invalidatePoints();
        content.querySelectorAll('.vx-heading-fold-toggle').forEach(button => {
            folding.setExpanded(button, document.getElementById(button.getAttribute('aria-controls')), expanded);
        });
    }
    window.qsnotePreview = {
        expandAll,
        findText() {
            expandAll();
            // DOM and QTextCursor offsets both count UTF-16 code units.
            findNodes = [];
            const selection = getSelection();
            const range = selection.rangeCount ? selection.getRangeAt(0) : null;
            const walker = document.createTreeWalker(content, NodeFilter.SHOW_TEXT);
            let text = '', start, end;
            for (let node = walker.nextNode(); node; node = walker.nextNode()) {
                const parent = node.parentElement;
                if (!node.length || parent.closest('button,style,script,.katex-mathml') || !parent.getClientRects().length) continue;
                findNodes.push({node, offset: text.length});
                if (range?.intersectsNode(node)) {
                    start ??= text.length + (range.startContainer === node ? range.startOffset : 0);
                    end = text.length + (range.endContainer === node ? range.endOffset : node.length);
                }
                text += node.data;
            }
            return {text, start: start ?? 0, end: end ?? 0};
        },
        selectMatch(generation, start, end) {
            if (generation !== revision || generation !== requestedRevision || !findNodes.length) return;
            const first = findNodes.find(item => item.offset + item.node.length > start) || findNodes.at(-1);
            const last = start === end ? first : findNodes.find(item => item.offset + item.node.length >= end);
            clearAnchor();
            folding.expandHiddenAncestors(first.node.parentElement);
            const selection = getSelection();
            selection.setBaseAndExtent(first.node, start - first.offset, last.node, end - last.offset);
            const rect = selection.getRangeAt(0).getBoundingClientRect();
            if (rect.top < 0 || rect.bottom > innerHeight) scrollBy(0, rect.top - innerHeight / 2);
        },
        setReaderStyle(options) {
            diagrams.clear();
            const line = revision >= 0 && revision === requestedRevision ? currentLine() : null;
            clearAnchor();
            invalidatePoints();
            const generation = revision;
            const root = document.documentElement;
            root.dataset.theme = options.theme;
            root.style.setProperty('--qsnote-surface', options.surface);
            root.style.setProperty('--qsnote-foreground', options.foreground);
            root.style.setProperty('--qsnote-scrollbar', options.scrollbar);
            root.style.setProperty('--qsnote-scrollbar-hover', options.scrollbarHover);
            root.style.fontFamily = options.fontFamily ? `${JSON.stringify(options.fontFamily)}, sans-serif` : '';
            root.style.fontSize = `${options.fontSize}px`;
            root.style.lineHeight = options.lineHeight;
            content.style.maxWidth = options.contentWidth ? `${options.contentWidth}px` : '';
            requestAnimationFrame(() => {
                if (line !== null && generation === revision && generation === requestedRevision) scrollToLine(line, false);
            });
        },
        headings() {
            return [...content.querySelectorAll('h1,h2,h3,h4,h5,h6')].map(node => ({
                title: node.textContent, level: Number(node.tagName.slice(1))
            }));
        },
        jumpToHeading(generation, index) {
            if (generation !== revision || generation !== requestedRevision) return;
            const target = content.querySelectorAll('h1,h2,h3,h4,h5,h6')[index];
            if (!target) return;
            clearAnchor();
            folding.expandHiddenAncestors(target);
            target.scrollIntoView();
        },
        jumpToAnchor(generation, id) {
            if (generation !== revision || generation !== requestedRevision) return;
            const target = document.getElementById(id);
            if (!target) return;
            clearAnchor();
            folding.expandHiddenAncestors(target);
            target.scrollIntoView();
        },
        setHeadingFolding(enabled) {
            clearAnchor();
            collapsedSections.clear();
            folding.setEnabled(enabled);
            decorateHeadings();
        },
        diagramIdAt(x, y) {
            const diagram = document.elementFromPoint(x, y)?.closest?.('.diagram');
            return diagram && diagram.id ? diagram.id : '';
        },
        renderDiagram(requestId, id) {
            renderDiagramPng(id).then(png => bridge.diagramPng(requestId, png || ''), () => bridge.diagramPng(requestId, ''));
        }
    };

    // Rasterise a rendered diagram to PNG. SVG diagrams are serialised and drawn to a
    // canvas; PlantUML is already a PNG data URL and is passed through verbatim.
    async function renderDiagramPng(id) {
        const diagram = document.getElementById(id);
        if (!diagram) return '';
        const picture = diagram.querySelector('img');
        if (picture && picture.src.startsWith('data:image/png;base64,')) {
            return picture.src.slice(picture.src.indexOf(',') + 1);
        }
        const svg = diagram.querySelector('svg');
        if (!svg) return '';
        const box = svg.viewBox.baseVal;
        const width = Math.ceil(box.width || svg.width.baseVal.value);
        const height = Math.ceil(box.height || svg.height.baseVal.value);
        if (!(width > 0 && height > 0)) return '';
        const clone = svg.cloneNode(true);
        if (!box.width) clone.setAttribute('viewBox', `0 0 ${width} ${height}`);
        // WaveDrom installs its stylesheet in the document rather than the SVG.
        document.querySelectorAll('head style').forEach(style => clone.prepend(style.cloneNode(true)));
        clone.setAttribute('width', width);
        clone.setAttribute('height', height);
        const image = new Image();
        await new Promise((resolve, reject) => {
            image.onload = resolve;
            image.onerror = () => reject(new Error(qsnoteTranslations.previewImageError));
            image.src = 'data:image/svg+xml;charset=utf-8,' + encodeURIComponent(new XMLSerializer().serializeToString(clone));
        });
        const canvas = document.createElement('canvas');
        canvas.width = width * 2;
        canvas.height = height * 2;
        canvas.getContext('2d').drawImage(image, 0, 0, canvas.width, canvas.height);
        const url = canvas.toDataURL('image/png');
        return url.slice(url.indexOf(',') + 1);
    }

    function points() {
        if (sourcePoints) return sourcePoints;
        const result = [{line: 0, y: 0}];
        content.querySelectorAll('[data-source-line]').forEach(node => {
            if (node.closest('.footnotes')) return;
            const line = Number(node.dataset.sourceLine);
            const y = node.getBoundingClientRect().top + scrollY;
            if (Number.isFinite(line) && node.getClientRects().length) result.push({line, y});
        });
        result.sort((a, b) => a.line - b.line || a.y - b.y);
        const unique = [];
        for (const point of result) {
            if (!unique.length || point.line > unique[unique.length - 1].line) unique.push(point);
        }
        unique.push({line: lineCount, y: document.documentElement.scrollHeight});
        sourcePoints = {byLine: unique, byY: unique.slice().sort((a, b) => a.y - b.y)};
        return sourcePoints;
    }
    function currentLine() {
        const map = points().byY;
        const y = scrollY;
        for (let i = 1; i < map.length; ++i) {
            if (map[i].y > y + 0.5) {
                const a = map[i - 1], b = map[i];
                return Math.round(a.line + (b.line - a.line) * Math.max(0, y - a.y) / Math.max(1, b.y - a.y));
            }
        }
        return lineCount - 1;
    }
    function scrollToPosition(y) {
        const token = ++scrollIgnoreToken;
        ignoreScroll = true;
        userScrollDirty = false;
        clearTimeout(scrollTimer);
        window.scrollTo(0, y);
        requestAnimationFrame(() => requestAnimationFrame(() => {
            if (token === scrollIgnoreToken) ignoreScroll = false;
        }));
    }
    function scrollToLine(line, reveal = true, center = false) {
        const clamped = Math.max(0, Math.min(line, lineCount));
        if (reveal && folding.isEnabled()) {
            const nodes = [...content.querySelectorAll('[data-source-line]')]
                .filter(node => !node.closest('.footnotes'))
                .sort((a, b) => Number(a.dataset.sourceLine) - Number(b.dataset.sourceLine));
            let target = nodes[0];
            for (const node of nodes) {
                if (Number(node.dataset.sourceLine) > clamped) break;
                target = node;
            }
            if (target) folding.expandHiddenAncestors(target);
        }
        anchoredLine = clamped;
        anchoredCentered = center;
        const map = points().byLine;
        for (let i = 1; i < map.length; ++i) {
            if (map[i].line >= clamped) {
                const a = map[i - 1], b = map[i];
                scrollToPosition(a.y + (b.y - a.y) * (clamped - a.line) / Math.max(1, b.line - a.line) - (center ? window.innerHeight / 2 : 0));
                return;
            }
        }
    }
    async function localImage(url, reset) {
        const old = reset ? null : await images.get(url);
        const result = await new Promise(resolve => bridge.localImage(url, old?.version || '', resolve));
        return result.version && result.version === old?.version ? old : result;
    }
    function updateArticle(root, reset) {
        const previous = content.firstElementChild;
        // Compare fully resolved markup so changes to links, numbering and source lines
        // propagate even when the corresponding Markdown paragraph was not edited.
        if (reset || folding.isEnabled() || !previous || previous.childNodes.length !== root.childNodes.length) {
            content.replaceChildren(root);
            return root;
        }
        let old = previous.firstChild;
        for (const node of Array.from(root.childNodes)) {
            const next = old.nextSibling;
            // Checkbox state may differ from the checked attribute after a click.
            if (!old.isEqualNode(node) || node.querySelector?.('input') || node.nodeName === 'INPUT') {
                old.replaceWith(node);
            }
            old = next;
        }
        return previous;
    }
    async function renderLatest() {
        if (rendering) return;
        rendering = true;
        try {
            while (pending) {
                // Mode switches resize the WebEngine viewport asynchronously. Wait for
                // layout before diagrams measure it; hidden pages do not receive frames.
                if (document.visibilityState === 'visible') {
                    await new Promise(resolve => requestAnimationFrame(resolve));
                }
                const request = pending;
                pending = null;
                const oldScrollY = request.reset ? 0 : scrollY;
                if (request.reset) collapsedSections.clear();
                else if (content.querySelector('.vx-heading-fold-toggle')) collapsedSections = foldedHeadings();
                const root = qsnoteArticle.markdown(request.text);
                const nextImages = new Map();
                if (request.baseUrl) {
                    for (const anchor of root.querySelectorAll('a[href]')) {
                        const href = anchor.getAttribute('href');
                        if (!href || href.startsWith('#')) continue;
                        try {
                            const url = new URL(href, request.baseUrl);
                            if (url.protocol === 'file:') anchor.href = url.href;
                        } catch (_) { /* Keep invalid links as written. */ }
                    }
                    await Promise.all(Array.from(root.querySelectorAll('img[src]'), async image => {
                        try {
                            const url = new URL(image.getAttribute('src'), request.baseUrl);
                            if (url.protocol === 'file:') {
                                if (!nextImages.has(url.href)) nextImages.set(url.href, localImage(url.href, request.reset));
                                const result = await nextImages.get(url.href);
                                if (result.data) image.src = result.data;
                                else image.removeAttribute('src');
                            } else image.src = url.href;
                        } catch (_) { /* Keep invalid image links as written. */ }
                    }));
                }
                if (request.revision !== requestedRevision) continue;
                ++scrollIgnoreToken;
                ignoreScroll = true;
                clearTimeout(scrollTimer);
                resetPending = false;
                images = nextImages;
                const width = window.innerWidth;
                const previous = !request.reset && width === diagramWidth ? diagrams : new Map();
                diagramWidth = width;
                diagrams = new Map();
                function remember(graph, language, source) {
                    // Python and PlantUML can depend on files outside the Markdown.
                    if (language === 'pyplot' || language === 'plantuml') return;
                    const key = language + '\n' + source;
                    if (!diagrams.has(key)) diagrams.set(key, []);
                    diagrams.get(key).push(graph);
                }
                findNodes = [];
                const article = updateArticle(root, request.reset);
                invalidatePoints();
                lineCount = request.text.split('\n').length;
                await qsnoteArticle.graphs(article, {
                    takeDiagram(language, source) {
                        const graph = previous.get(language + '\n' + source)?.shift();
                        if (graph) remember(graph, language, source);
                        return graph;
                    },
                    diagramRendered: remember,
                    mindmap: source => new Promise(resolve => bridge.mermaidMindmap(source, resolve)),
                    markmapPreview: (host, source) => markmaps.set(host, qsnoteMarkmap.preview(host, source)),
                    cancelled: () => request.revision !== requestedRevision,
                    pyplot: (source, id) => new Promise(resolve => {
                        const receive = (generation, renderedId, data, error) => {
                            if (generation !== request.revision || renderedId !== id) return;
                            bridge.pyplotRendered.disconnect(receive);
                            resolve({data, error});
                        };
                        bridge.pyplotRendered.connect(receive);
                        bridge.renderPyplot(source, request.revision, id);
                    }),
                    plantUml: (source, id) => new Promise(resolve => {
                        const receive = (generation, renderedId, data, error) => {
                            if (generation !== request.revision || renderedId !== id) return;
                            bridge.plantUmlRendered.disconnect(receive);
                            resolve({data, error});
                        };
                        bridge.plantUmlRendered.connect(receive);
                        bridge.renderPlantUml(source, request.revision, id);
                    })
                });
                for (const [host, map] of markmaps) {
                    if (!host.isConnected) {
                        map.destroy();
                        markmaps.delete(host);
                    }
                }
                if (request.revision !== requestedRevision) continue;
                decorateHeadings(collapsedSections);
                revision = request.revision;
                // Content edits must not round the viewport position to a source line.
                if (requestedLine !== null) {
                    scrollToLine(requestedLine, true, requestedLineCentered);
                } else {
                    clearAnchor();
                    scrollToPosition(oldScrollY);
                }
                requestedLine = null;
                bridge.rendered(revision);
            }
        } finally {
            rendering = false;
        }
    }
    let scrollTimer;
    window.addEventListener('scroll', () => {
        if (ignoreScroll || rendering) return;
        clearAnchor();
        userScrollDirty = true;
        clearTimeout(scrollTimer);
        scrollTimer = setTimeout(() => {
            userScrollDirty = false;
            bridge.sourceLine(revision, currentLine());
        }, 80);
    }, {passive: true});
    content.addEventListener('change', event => {
        if (!event.target.matches('input.task-list-item-checkbox')) return;
        const line = event.target.closest('[data-source-line]');
        if (line) bridge.taskChanged(revision, Number(line.dataset.sourceLine), event.target.checked);
    });
    content.addEventListener('click', event => {
        const anchor = event.target.closest('a[href^="#"]');
        if (anchor) {
            let target;
            try { target = document.getElementById(decodeURIComponent(anchor.hash.slice(1))); } catch (_) { return; }
            if (target) {
                event.preventDefault();
                clearAnchor();
                folding.expandHiddenAncestors(target);
                target.scrollIntoView();
            }
            return;
        }
        const link = event.target.closest('a[href]');
        if (link && link.protocol === 'file:') {
            event.preventDefault();
            if (!rendering && revision === requestedRevision) bridge.openLocalLink(revision, link.href);
            return;
        }
        const image = event.target.closest('img');
        if (!image) return;
        event.preventDefault();
        const dialog = document.createElement('dialog');
        dialog.className = 'image-viewer';
        dialog.append(image.cloneNode());
        document.body.append(dialog);
        dialog.addEventListener('click', () => dialog.close());
        dialog.addEventListener('close', () => dialog.remove());
        dialog.showModal();
    });
    new QWebChannel(qt.webChannelTransport, channel => {
        bridge = channel.objects.previewBridge;
        bridge.documentChanged.connect((text, generation, reset, baseUrl) => {
            requestedRevision = generation;
            if (reset) {
                resetPending = true;
                requestedLine = 0;
                requestedLineCentered = false;
            }
            pending = {text, revision: generation, reset: resetPending, baseUrl};
            renderLatest();
        });
        bridge.scrollRequested.connect((generation, line, center) => {
            if (generation !== requestedRevision) return;
            if (rendering) {
                requestedLine = line;
                requestedLineCentered = center;
            } else scrollToLine(line, true, center);
        });
        bridge.syncLineRequested.connect((requestId, generation, onlyIfUserScrolled) => {
            if (generation !== requestedRevision) {
                bridge.syncLineResult(requestId, -1);
                return;
            }
            if (rendering) {
                const line = onlyIfUserScrolled ? -1
                    : (requestedLine !== null ? requestedLine : (anchoredLine !== null ? anchoredLine : -1));
                bridge.syncLineResult(requestId, line);
                return;
            }
            if (onlyIfUserScrolled) {
                if (!userScrollDirty) {
                    bridge.syncLineResult(requestId, -1);
                    return;
                }
                clearTimeout(scrollTimer);
                userScrollDirty = false;
                bridge.syncLineResult(requestId, currentLine());
                return;
            }
            if (ignoreScroll && anchoredLine !== null) {
                bridge.syncLineResult(requestId, anchoredLine);
                return;
            }
            clearTimeout(scrollTimer);
            userScrollDirty = false;
            bridge.syncLineResult(requestId, currentLine());
        });
        bridge.ready();
    });
})();
