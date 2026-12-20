// Mermaid SVG labels (htmlLabels: false) print inline <b>/<strong>/<i>/<em> tags as words; turn them into tspan styles.
window.qsnoteMermaidLabels = root => {
    for (const text of root.querySelectorAll('text')) {
        let bold = false, italic = false;
        for (const row of text.querySelectorAll('tspan.text-outer-tspan')) {
            let first = true;
            for (const word of row.querySelectorAll('tspan.text-inner-tspan')) {
                const tag = /^\s*<(\/?)(b|strong|i|em)>$/i.exec(word.textContent);
                if (tag) {
                    if (/^[bs]/i.test(tag[2])) bold = !tag[1]; else italic = !tag[1];
                    word.remove();
                    continue;
                }
                if (first) word.textContent = word.textContent.trimStart();
                first = false;
                if (bold) word.setAttribute('font-weight', 'bold');
                if (italic) word.setAttribute('font-style', 'italic');
            }
        }
    }
};
