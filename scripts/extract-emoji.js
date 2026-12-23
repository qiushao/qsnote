// Refresh the offline dictionary from the vendored markdown-it-emoji 1.4.0 (MIT).
// node scripts/extract-emoji.js > src/resources/emoji.json
const markdown = require('../third_party/vnote-web/markdown-it/markdown-it.min.js')();
const emoji = require('../third_party/vnote-web/markdown-it/markdown-it-emoji.min.js');
function capture(target, {defs, shortcuts}) {
    const entries = {};
    for (const [name, glyph] of Object.entries(defs)) entries[':' + name + ':'] = glyph;
    for (const [name, forms] of Object.entries(shortcuts)) {
        for (const form of forms) entries[form] = defs[name];
    }
    console.log(JSON.stringify(entries, null, 2));
    return {defs, shortcuts, enabled: []};
}
emoji({renderer: markdown.renderer, core: markdown.core, utils: {...markdown.utils, assign: capture}});
