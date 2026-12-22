(() => {
    'use strict';
    const root = document.getElementById('render');
    let css = '', serial = 0, viz;
    // The bridge submits one card at a time. Keep dependency order and retry failed loads.
    const loaded = new Set();
    async function load(...paths) {
        for (const path of paths) {
            if (loaded.has(path)) continue;
            await new Promise((resolve, reject) => {
                const style = path.endsWith('.css');
                const element = document.createElement(style ? 'link' : 'script');
                element.onload = resolve;
                element.onerror = () => {
                    element.remove();
                    reject(new Error(path));
                };
                if (style) {
                    element.rel = 'stylesheet';
                    element.href = path;
                    document.head.prepend(element);
                } else {
                    element.src = path;
                    document.head.append(element);
                }
            });
            loaded.add(path);
        }
    }

    async function raster(svg, width, height, scale) {
        svg.setAttribute('width', width);
        svg.setAttribute('height', height);
        const image = new Image();
        const xml = new XMLSerializer().serializeToString(svg);
        await new Promise((resolve, reject) => {
            image.onload = resolve;
            image.onerror = () => reject(new Error(qsnoteTranslations.previewImageError));
            image.src = `data:image/svg+xml;charset=utf-8,${encodeURIComponent(xml)}`;
        });
        const canvas = document.createElement('canvas');
        canvas.width = Math.ceil(width * scale);
        canvas.height = Math.ceil(height * scale);
        canvas.getContext('2d').drawImage(image, 0, 0, canvas.width, canvas.height);
        return canvas.toDataURL('image/png').split(',')[1];
    }

    async function math(request) {
        await load('vendor/katex/katex.min.css', 'vendor/katex/katex.min.js');
        let text = request.text;
        if (request.language === 'mathjax') {
            // VNote's mathjax fences also accept explicit TeX delimiters.
            text = text.trim().replace(/^\$\$([\s\S]*)\$\$$/, '$1')
                .replace(/^\\\[([\s\S]*)\\\]$/, '$1');
        }
        root.style.cssText = `display:inline-block;width:max-content;white-space:nowrap;padding:2px;font-size:${request.fontSize}px;color:${request.color}`;
        katex.render(text, root, {displayMode: request.display, throwOnError: true, trust: false, output: 'html'});
        root.getBoundingClientRect();
        await Promise.all([...document.fonts].filter(font => font.family.includes('KaTeX') && font.status === 'loading')
            .map(font => font.loaded));
        const width = Math.ceil(root.getBoundingClientRect().width);
        const height = Math.ceil(root.getBoundingClientRect().height);
        const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
        const foreign = document.createElementNS(svg.namespaceURI, 'foreignObject');
        foreign.setAttribute('width', width);
        foreign.setAttribute('height', height);
        const wrapper = document.createElementNS('http://www.w3.org/1999/xhtml', 'div');
        const style = document.createElementNS(wrapper.namespaceURI, 'style');
        style.textContent = css + '\n.katex-display{margin:0}';
        wrapper.append(style, root.cloneNode(true));
        foreign.append(wrapper);
        svg.append(foreign);
        return {png: await raster(svg, width, height, request.scale * 2), width, height};
    }

    async function graph(request) {
        root.style.cssText = `display:block;width:${request.graphWidth}px;padding:0;background:white;color:black`;
        const id = `inplace-${++serial}`;
        if (request.language === 'function-plot' || request.language === 'plot') {
            await load('vendor/function-plot/function-plot.js', 'vendor/json5/json5.min.js', 'simple-plot.js', 'plot.js');
            qsnotePlot(root, request.text, request.graphWidth, false, request.language);
        } else if (request.language === 'layer-arch') {
            await load('layer-arch.js');
            qsnoteLayerArch(root, request.text, request.graphWidth);
        } else if (request.language === 'markmap') {
            await load('vendor/markmap/markmap.min.js');
            await qsnoteMarkmap.snapshot(root, request.text);
        } else if (request.language === 'mermaid') {
            if (!window.mermaid) {
                await load('mermaid-labels.js', 'vendor/mermaid/mermaid.min.js');
                mermaid.initialize({startOnLoad: false, securityLevel: 'strict', suppressErrorRendering: true,
                    theme: 'default', flowchart: {htmlLabels: false}});
            }
            // Render inside the sized host: the hidden page has no viewport width.
            const result = await mermaid.render(id, request.text, root);
            root.innerHTML = result.svg;
            qsnoteMermaidLabels(root);
        } else if (['flow', 'flowchart'].includes(request.language)) {
            const host = document.createElement('div');
            await load('vendor/flowchart.js/raphael.min.js', 'vendor/flowchart.js/flowchart.min.js');
            host.id = id;
            root.append(host);
            flowchart.parse(request.text).drawSVG(id);
        } else if (['wave', 'wavedrom'].includes(request.language)) {
            const host = document.createElement('div');
            await load('vendor/wavedrom/theme-default.js', 'vendor/wavedrom/wavedrom.min.js');
            host.id = 'wave-0';
            root.append(host);
            WaveDrom.RenderWaveForm(0, JSON.parse(request.text), 'wave-');
        } else {
            await load('vendor/viz.js/viz.js', 'vendor/viz.js/full.render.js');
            if (!viz) viz = new Viz();
            try {
                root.append(await viz.renderSVGElement(request.text, {engine: request.language === 'graphviz' ? 'dot' : request.language}));
            } catch (error) {
                viz = new Viz();
                throw error;
            }
        }
        const svg = root.querySelector('svg');
        if (!svg) throw new Error(qsnoteTranslations.missingDiagram);
        const box = svg.viewBox.baseVal;
        const width = box.width || svg.width.baseVal.value;
        const height = box.height || svg.height.baseVal.value;
        if (!(width > 0 && height > 0)) throw new Error(qsnoteTranslations.diagramSizeError);
        if (!box.width) svg.setAttribute('viewBox', `0 0 ${width} ${height}`);
        return {png: await raster(svg, width, height, request.scale * request.zoom * 2),
            width: Math.ceil(width * request.zoom), height: Math.ceil(height * request.zoom)};
    }

    function highlightCssText() {
        const sheet = [...document.styleSheets].find(value => value.href && value.href.endsWith('/highlight.css'));
        if (!sheet) return '';
        return [...sheet.cssRules].map(rule => rule.cssText).join('\n');
    }

    const darkTokenCss = `
.token.comment,.token.prolog,.token.doctype,.token.cdata { color: #7f8794; }
.token.punctuation { color: #abb2bf; }
.token.property,.token.tag,.token.boolean,.token.number,.token.constant,.token.symbol,.token.deleted { color: #d19a66; }
.token.selector,.token.attr-name,.token.string,.token.char,.token.builtin,.token.inserted { color: #98c379; }
.token.operator,.token.entity,.token.url { color: #56b6c2; }
.token.atrule,.token.attr-value,.token.keyword { color: #c678dd; }
.token.function,.token.class-name { color: #61aeee; }
.token.regex,.token.important,.token.variable { color: #e06c75; }`;

    async function rasterHtml(innerHtml, styleText, width, scale) {
        root.style.cssText = `display:block;width:${width}px;padding:0;margin:0;box-sizing:border-box`;
        root.innerHTML = `<style>${styleText}</style>${innerHtml}`;
        root.getBoundingClientRect();
        const rect = root.getBoundingClientRect();
        const w = Math.max(1, Math.ceil(rect.width));
        const h = Math.max(1, Math.ceil(rect.height));
        const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
        const foreign = document.createElementNS(svg.namespaceURI, 'foreignObject');
        foreign.setAttribute('width', w);
        foreign.setAttribute('height', h);
        const wrapper = document.createElementNS('http://www.w3.org/1999/xhtml', 'div');
        wrapper.setAttribute('style', `width:${w}px;margin:0;padding:0;box-sizing:border-box`);
        const style = document.createElementNS(wrapper.namespaceURI, 'style');
        style.textContent = styleText;
        wrapper.append(style);
        const content = document.createElementNS(wrapper.namespaceURI, 'div');
        content.innerHTML = innerHtml;
        wrapper.append(content);
        foreign.append(wrapper);
        svg.append(foreign);
        return {png: await raster(svg, w, h, scale * 2), width: w, height: h};
    }

    async function codeBlock(request) {
        const lang = (request.codeLanguage || '').toLowerCase();
        const prismLang = lang === 'pyplot' ? 'python' : lang;
        const source = request.text.replace(/\n$/, '');
        const highlighted = prismLang && Prism.languages[prismLang]
            ? Prism.highlight(source, Prism.languages[prismLang], prismLang)
            : Prism.util.encode(source);
        const dark = Boolean(request.dark);
        const bg = dark ? '#282c34' : '#fafafa';
        const fg = dark ? '#abb2bf' : '#383a42';
        const headerBg = dark ? '#21252b' : '#ececee';
        const labelColor = dark ? '#9da4b1' : '#8b8f99';
        const borderColor = dark ? '#3b4048' : '#e2e5ea';
        const codeFontSize = Math.max(11, Math.round(request.fontSize * 0.92));
        const styleText = `
${highlightCssText()}
${dark ? darkTokenCss : ''}
.cb-wrap { padding: 4px 6px 12px 6px; box-sizing: border-box; }
figure.code-block {
  position: relative; overflow: hidden; margin: 0; padding-top: 34px;
  border-radius: 8px; background: ${headerBg}; border: 1px solid ${borderColor};
  box-shadow: 0 3px 10px rgba(0,0,0,${dark ? '.32' : '.08'});
}
.cb-dots {
  position: absolute; top: 11px; left: 14px; width: 12px; height: 12px;
  border-radius: 50%; background: #fc625d;
  box-shadow: 20px 0 #fdbc40, 40px 0 #35cd4b;
}
.cb-lang {
  position: absolute; top: 11px; left: 50%; transform: translateX(-50%);
  font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, "Liberation Mono", monospace;
  font-size: 11px; line-height: 12px; color: ${labelColor};
  letter-spacing: .06em; text-transform: uppercase;
}
figure.code-block pre {
  margin: 0; padding: 14px 16px; background: ${bg}; color: ${fg};
  font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, "Liberation Mono", monospace;
  font-size: ${codeFontSize}px; line-height: 1.6;
  white-space: pre-wrap; overflow-wrap: anywhere;
}
figure.code-block pre code { font-family: inherit; font-size: inherit; background: none; color: inherit; padding: 0; }`;
        const langBadge = lang ? `<span class="cb-lang">${Prism.util.encode(lang)}</span>` : '';
        const html = `<div class="cb-wrap"><figure class="code-block"><span class="cb-dots"></span>${langBadge}<pre><code>${highlighted || ' '}</code></pre></figure></div>`;
        return rasterHtml(html, styleText, request.graphWidth, request.scale);
    }

    async function indentedCode(request) {
        const source = request.text.replace(/\n$/, '');
        const dark = Boolean(request.dark);
        const bg = dark ? '#282c34' : '#fafafa';
        const fg = dark ? '#abb2bf' : '#383a42';
        const borderColor = dark ? '#3b4048' : '#e2e5ea';
        const codeFontSize = Math.max(11, Math.round(request.fontSize * 0.92));
        const styleText = `
.ic-wrap { padding: 2px 2px 4px 2px; box-sizing: border-box; }
pre.ic-pre {
  margin: 0; padding: 14px 16px; border-radius: 6px;
  background: ${bg}; color: ${fg}; border: 1px solid ${borderColor};
  font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, "Liberation Mono", monospace;
  font-size: ${codeFontSize}px; line-height: 1.6;
  white-space: pre-wrap; overflow-wrap: anywhere;
}`;
        const html = `<div class="ic-wrap"><pre class="ic-pre"><code>${Prism.util.encode(source) || ' '}</code></pre></div>`;
        return rasterHtml(html, styleText, request.graphWidth, request.scale);
    }

    async function articleBlock(request) {
        await load('vendor/markdown-it/markdown-it.min.js', 'vendor/markdown-it/xss.min.js',
            'vendor/markdown-it/markdown-it-container.min.js', 'vendor/markdown-it/markdown-it-mark.min.js',
            'vendor/markdown-it/markdown-it-sub.min.js', 'vendor/markdown-it/markdown-it-sup.min.js',
            'vendor/markdown-it/markdown-it-emoji.min.js');
        const md = markdownit({html: false, linkify: true, maxNesting: 500});
        md.use(markdownitContainer, 'steps')
            .use(markdownitContainer, 'alert', {
                validate: text => /^alert-\w+$/.test(text.trim()),
                render: (tokens, index) => tokens[index].nesting === 1
                    ? `<aside class="${tokens[index].info.trim()}">` : '</aside>\n'
            })
            .use(markdownitMark)
            .use(markdownitSub)
            .use(markdownitSup)
            .use(markdownitEmoji);
        const host = document.createElement('div');
        if (request.language === 'frontmatter') {
            host.innerHTML = `<div class="fm-bar"><span class="fm-arrow">▸</span><span>${Prism.util.encode(qsnoteTranslations.metadata || '元数据')}</span></div>`;
        } else if (request.language === 'toc') {
            host.innerHTML = `<nav class="toc-card">${md.render(request.text)}</nav>`;
        } else {
            host.innerHTML = md.render(request.text);
        }
        // GitHub-style alerts (> [!NOTE] etc.)
        for (const quote of [...host.querySelectorAll('blockquote')]) {
            const paragraph = quote.querySelector(':scope > p');
            const marker = paragraph?.firstChild;
            const match = marker?.nodeType === 3
                && /^\s*\[!(note|tip|important|warning|caution)\][ \t]*(\n|$)/i.exec(marker.textContent);
            if (!match) continue;
            marker.textContent = marker.textContent.slice(match[0].length);
            if (!paragraph.textContent.trim()) paragraph.remove();
            const type = match[1].toLowerCase();
            const title = document.createElement('p');
            title.className = 'alert-title';
            title.textContent = type[0].toUpperCase() + type.slice(1);
            const aside = document.createElement('aside');
            aside.className = `alert-${type}`;
            aside.append(title);
            while (quote.firstChild) aside.append(quote.firstChild);
            quote.replaceWith(aside);
        }
        // Steps timeline transform
        for (const list of host.querySelectorAll('.steps > ol')) {
            for (const item of list.children) {
                if (item.tagName !== 'LI') continue;
                let paragraphs = item.querySelectorAll(':scope > p');
                if (!paragraphs.length) {
                    const html = item.innerHTML.trim();
                    const newline = html.indexOf('\n');
                    item.innerHTML = newline > -1
                        ? `<p>${html.slice(0, newline)}</p><p>${html.slice(newline + 1)}</p>`
                        : `<p>${html}</p>`;
                    paragraphs = item.querySelectorAll(':scope > p');
                }
                paragraphs.forEach((paragraph, index) => paragraph.classList.add(index === 0 ? 't' : 'd'));
                const title = item.querySelector('.t strong');
                if (title && title.textContent.startsWith('★')) {
                    item.classList.add('k');
                    title.textContent = title.textContent.slice(1);
                }
            }
        }
        const dark = Boolean(request.dark);
        const surface = request.surface || (dark ? '#1a1e26' : '#ffffff');
        const fg = request.color || (dark ? '#e6edf3' : '#24292f');
        const ruleColor = dark ? '#485463' : '#cfd1c7';
        const badgeBorder = dark ? '#566070' : '#afb3a7';
        const badgeText = dark ? '#9da4b1' : '#7c8078';
        const keyColor = dark ? '#e06c75' : '#b93a1c';
        const descColor = dark ? '#aab6c4' : '#4d524c';
        const inlineCodeBg = dark ? '#282c34' : '#fcfaf2';
        const inlineCodeFg = dark ? '#d05a6e' : '#cb1b45';
        const linkColor = dark ? '#8cb4ff' : '#3567c7';
        const fontFamily = request.fontFamily
            ? `"${request.fontFamily.replace(/"/g, '')}", system-ui, sans-serif`
            : 'system-ui, sans-serif';
        const styleText = `
.ab-wrap {
  padding: 4px 2px 6px 2px; box-sizing: border-box;
  font-family: ${fontFamily}; font-size: ${request.fontSize}px; line-height: 1.75;
  color: ${fg}; overflow-wrap: anywhere;
}
.ab-wrap p { margin: .4em 0; }
.ab-wrap p:first-child { margin-top: 0; }
.ab-wrap p:last-child { margin-bottom: 0; }
.ab-wrap code {
  font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, "Liberation Mono", monospace;
  background: ${inlineCodeBg}; color: ${inlineCodeFg}; padding: 1px 4px; border-radius: 3px; font-size: .9em;
}
.ab-wrap a { color: ${linkColor}; text-decoration: underline; }
.ab-wrap mark { background: #ffff76; color: #222222; padding: 0 2px; border-radius: 2px; }
aside {
  padding: 12px 14px; border-radius: 8px;
  background: ${dark ? '#25364e' : '#eef4ff'};
  border-left: 4px solid #3b6fd4;
}
aside .alert-title { font-weight: 600; margin: 0 0 .3em; }
aside.alert-note { background: ${dark ? '#1b2e44' : '#ddf4ff'}; border-left-color: #0969da; }
aside.alert-note .alert-title { color: ${dark ? '#58a6ff' : '#0969da'}; }
aside.alert-tip { background: ${dark ? '#183226' : '#dafbe1'}; border-left-color: #1a7f37; }
aside.alert-tip .alert-title { color: ${dark ? '#3fb950' : '#1a7f37'}; }
aside.alert-important { background: ${dark ? '#2b2042' : '#fbefff'}; border-left-color: #8250df; }
aside.alert-important .alert-title { color: ${dark ? '#bc8cff' : '#8250df'}; }
aside.alert-warning { background: ${dark ? '#362c16' : '#fff8c5'}; border-left-color: #9a6700; }
aside.alert-warning .alert-title { color: ${dark ? '#d29922' : '#9a6700'}; }
aside.alert-caution { background: ${dark ? '#3a1f24' : '#ffebe9'}; border-left-color: #cf222e; }
aside.alert-caution .alert-title { color: ${dark ? '#f85149' : '#cf222e'}; }
.steps > ol { list-style: none; counter-reset: qsnote-step; margin: 4px 0 0; padding: 0; }
.steps > ol > li {
  position: relative; margin-left: 13px; padding: 0 0 24px 42px;
  counter-increment: qsnote-step; border-left: 1px solid ${ruleColor};
}
.steps > ol > li:last-child { border-left-color: transparent; padding-bottom: 0; }
.steps > ol > li::before {
  content: counter(qsnote-step, decimal-leading-zero);
  position: absolute; left: -14px; top: -1px; box-sizing: border-box;
  width: 28px; height: 28px; background: ${surface};
  border: 1px solid ${badgeBorder};
  font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, "Liberation Mono", monospace;
  font-size: 9px; line-height: 26px; text-align: center; color: ${badgeText};
}
.steps > ol > li.k::before { border-color: ${keyColor}; color: ${keyColor}; }
.steps .t { margin: 0 0 4px; font-size: .95em; font-weight: 600; line-height: 1.6; }
.steps .d { margin: 0; font-size: .88em; line-height: 1.8; color: ${descColor}; }
.fm-bar {
  display: inline-flex; align-items: center; gap: 6px; padding: 4px 10px;
  border-radius: 6px; font-size: .88em; color: ${descColor};
  background: ${dark ? '#262b36' : '#f1f3f6'}; border: 1px solid ${ruleColor};
}
.fm-arrow { font-size: .8em; }
.toc-card ul { margin: 4px 0; padding-left: 20px; }
.toc-card li { margin: 2px 0; color: ${linkColor}; }`;
        const html = `<div class="ab-wrap">${host.innerHTML}</div>`;
        return rasterHtml(html, styleText, request.graphWidth, request.scale);
    }

    function highlightStyles() {
        const styles = {};
        const sheet = [...document.styleSheets].find(value => value.href && value.href.endsWith('/highlight.css'));
        for (const rule of sheet.cssRules) {
            const format = {};
            if (rule.style.color) {
                format.color = rule.style.color.replace(/rgb\((\d+),\s*(\d+),\s*(\d+)\)/,
                    (_, r, g, b) => '#' + [r, g, b].map(value => Number(value).toString(16).padStart(2, '0')).join(''));
            }
            if (rule.style.fontWeight) format.bold = rule.style.fontWeight === 'bold';
            if (rule.style.fontStyle) format.italic = rule.style.fontStyle === 'italic';
            for (const selector of rule.selectorText.split(',')) {
                const name = selector.trim();
                if (!name.startsWith('.token.')) continue;
                for (const token of name.slice(7).split('.')) {
                    styles[token] = Object.assign(styles[token] || {}, format);
                }
            }
        }
        return styles;
    }

    // Preserve Prism's multi-line grammar while giving the Qt line parser balanced spans.
    function lineHtml(node) {
        if (node.nodeType === Node.TEXT_NODE) return Prism.util.encode(node.textContent);
        const content = [...node.childNodes].map(lineHtml).join('');
        if (node.tagName !== 'SPAN') return content;
        return content.split('\n').map(line => `<span class="${node.className}">${line}</span>`).join('\n');
    }

    new QWebChannel(qt.webChannelTransport, channel => {
        const bridge = channel.objects.inplaceBridge;
        bridge.highlightRequested.connect((index, timeStamp, text) => {
            const match = /^(`{3,}|~{3,})[^\S\n]*(\S+)?[^\n]*\n([\s\S]*)\n\1\s*$/.exec(text);
            if (match && match[2]?.toLowerCase() === 'pyplot') match[2] = 'python';
            let html = '';
            if (match && match[2] && Prism.languages[match[2]]) {
                const container = document.createElement('div');
                container.innerHTML = Prism.highlight(match[3], Prism.languages[match[2]], match[2]);
                html = lineHtml(container);
            }
            bridge.highlighted(index, timeStamp, html);
        });
        bridge.stylesheetReady.connect(value => { css = value; });
        bridge.renderRequested.connect(async json => {
            const request = JSON.parse(json);
            root.replaceChildren();
            try {
                let result;
                if (['math', 'mathjax'].includes(request.language)) result = await math(request);
                else if (request.language === 'codeblock') result = await codeBlock(request);
                else if (request.language === 'indentedcode') result = await indentedCode(request);
                else if (['steps', 'alert', 'toc', 'frontmatter'].includes(request.language)) result = await articleBlock(request);
                else result = await graph(request);
                bridge.rendered(request.generation, request.index, result.png, result.width, result.height, '');
            } catch (error) {
                bridge.rendered(request.generation, request.index, '', 0, 0, String(error.message || error));
            } finally {
                root.replaceChildren();
            }
        });
        bridge.ready(highlightStyles());
    });
})();
