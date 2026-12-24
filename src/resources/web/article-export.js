'use strict';
window.qsnoteExport = {
    serialize(root) {
        root.querySelectorAll('.code-toolbar > .toolbar').forEach(toolbar => toolbar.remove());
        root.querySelectorAll('input[type=checkbox]').forEach(input => input.disabled = true);
        root.querySelectorAll('[data-source-line]').forEach(node => {
            node.removeAttribute('data-source-line');
            node.classList.remove('source-line');
            if (!node.className) node.removeAttribute('class');
        });
        return new XMLSerializer().serializeToString(root);
    },
    prepare(text) {
        // The standalone export page has no view; give width-dependent diagrams a layout width.
        document.body.style.width = '1024px';
        console.info("Export: Markdown parse begin");
        const root = qsnoteArticle.markdown(text, true);
        document.getElementById('content').replaceChildren(root);
        const codes = [...root.querySelectorAll('pre > code')];
        const math = !!root.querySelector('eq, eqn');
        if (!codes.length && !math && !root.querySelector('.diagram svg')) return {html: this.serialize(root)};
        return {
            math,
            mindmaps: codes.filter(code => qsnoteArticle.codeLanguage(code) === 'mermaid' && /^\s*mindmap\s*\n/.test(code.textContent))
                .map(code => code.textContent),
            plantUml: codes.filter(code => qsnoteArticle.codeLanguage(code) === 'plantuml').map(code => code.textContent),
            pyplot: codes.filter(code => qsnoteArticle.codeLanguage(code) === 'pyplot')
                .map((code, index) => ({source: code.textContent, line: code.dataset.sourceLine || 0, index: String(index)}))
        };
    },
    async finish(plantUml, pyplot, mathCss, foreground, strict = true, mindmaps = {}) {
        try {
            const root = document.querySelector('.qsnote-article');
            window.exportStage = qsnoteTranslations.diagram;
            console.info("Export: graphs begin");
            let pyplotIndex = 0;
            const resolveGraphic = entry => {
                if (entry && typeof entry === 'object') return entry;
                return {data: entry};
            };
            await qsnoteArticle.graphs(root, {
                strict: strict !== false,
                log: details => console.info("Export graph: " + JSON.stringify(details)),
                mindmap: source => mindmaps[source],
                plantUml: async source => resolveGraphic(plantUml[source]),
                pyplot: async () => resolveGraphic(pyplot[String(pyplotIndex++)])
            });
            console.info("Export: graphs completed; rasterization begin");
            // Freeze generated graphics for readers without JavaScript or SVG support.
            for (const node of root.querySelectorAll('eq,eqn,.diagram svg')) {
                window.exportStage = node.tagName;
                let svg, width, height;
                const math = node.tagName.toLowerCase() !== 'svg';
                const alt = math ? node.querySelector('annotation')?.textContent || '' :
                    (node.id.startsWith('mermaid') ? 'Mermaid' : qsnoteTranslations.diagram) + ' ' + qsnoteTranslations.diagram;
                if (math) {
                    const host = document.createElement('div');
                    host.style.cssText = `display:inline-block;width:max-content;white-space:nowrap;padding:2px;font-size:16px;color:${foreground || '#24292f'}`;
                    host.innerHTML = node.innerHTML;
                    const style = document.createElement('style');
                    style.textContent = mathCss + '\n.katex-display{margin:0}';
                    host.prepend(style);
                    document.body.append(host);
                    host.getBoundingClientRect();
                    window.exportStage = qsnoteTranslations.mathFonts;
                    await Promise.all([...document.fonts].filter(font => font.family.includes('KaTeX') && font.status === 'loading')
                        .map(font => font.loaded));
                    width = Math.ceil(host.getBoundingClientRect().width);
                    height = Math.ceil(host.getBoundingClientRect().height);
                    svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
                    const foreign = document.createElementNS(svg.namespaceURI, 'foreignObject');
                    foreign.setAttribute('width', width);
                    foreign.setAttribute('height', height);
                    foreign.append(host);
                    svg.append(foreign);
                } else {
                    svg = node.cloneNode(true);
                    width = Math.ceil(node.viewBox.baseVal.width || node.width.baseVal.value);
                    height = Math.ceil(node.viewBox.baseVal.height || node.height.baseVal.value);
                    if (!svg.viewBox.baseVal.width) svg.setAttribute('viewBox', `0 0 ${width} ${height}`);
                    // WaveDrom installs its stylesheet in the document rather than the SVG.
                    document.querySelectorAll('head style').forEach(style => svg.prepend(style.cloneNode(true)));
                }
                console.info("Export dimensions: " + JSON.stringify({
                    tag: node.tagName, id: node.id, graph: node.closest('.diagram')?.id,
                    sourceLine: node.closest('[data-source-line]')?.dataset.sourceLine,
                    width, height, viewBox: node.getAttribute('viewBox'),
                    svgWidth: node.getAttribute('width'), svgHeight: node.getAttribute('height'),
                    bounds: node.getBoundingClientRect().toJSON(), alt
                }));
                if (!(width > 0 && height > 0)) console.error("Export invalid node: " + node.outerHTML);
                if (!(width > 0 && height > 0)) throw new Error(qsnoteTranslations.imageSizeError);
                svg.setAttribute('width', width);
                svg.setAttribute('height', height);
                window.exportStage = qsnoteTranslations.image + alt;
                const image = new Image();
                await new Promise((resolve, reject) => {
                    image.onload = resolve;
                    image.onerror = () => reject(new Error(qsnoteTranslations.imageConversionError));
                    image.src = 'data:image/svg+xml;charset=utf-8,' + encodeURIComponent(new XMLSerializer().serializeToString(svg));
                });
                const canvas = document.createElement('canvas');
                canvas.width = width * 2;
                canvas.height = height * 2;
                canvas.getContext('2d').drawImage(image, 0, 0, canvas.width, canvas.height);
                const output = new Image(width, height);
                output.style.width = `${width}px`;
                output.src = canvas.toDataURL('image/png');
                output.alt = alt;
                if (math) output.className = node.tagName.toLowerCase() === 'eq' ? 'math-inline' : 'math-display';
                node.replaceWith(output);
                console.info("Export: rasterization completed " + alt);
            }
            window.exportResult = {html: this.serialize(root)};
            console.info("Export: serialization completed");
        } catch (error) {
            console.error("Export failed at " + window.exportStage + ": " + (error.stack || error));
            window.exportResult = {error: String(error.message || error)};
        }
        document.title = 'article-export-ready';
    }
};
