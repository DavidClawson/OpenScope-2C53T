// Translations, for the page and for check_translations.mjs: encoding a text
// the way the firmware stores it, and checking that it can be shown.
const BUF2 = 512;                       // sim_text_buf(): the second string
const CONV = /%[-+ #0-9.lhz]*[a-zA-Z]|%%/g;
export const PAGES = { 'windows-1252': 1, 'windows-1251': 2 };     // sim_text_clear()

const tables = {};
function table(page) {
  if (!tables[page]) {
    tables[page] = new Map();
    for (let b = 0x20; b < 256; b++) {
      if (b === 0x7f) continue;
      const c = new TextDecoder(page).decode(new Uint8Array([b]));
      if (c >= ' ' && !(c >= '\x7f' && c < '\xa0')) tables[page].set(c, b);
    }
  }
  return tables[page];
}

export const conversions = s => s.match(CONV) ?? [];

// -> bytes, and the characters the code page doesn't have
export function encode(text, page) {
  const t = table(page), bytes = [], bad = new Set();
  for (const c of text) if (t.has(c)) bytes.push(t.get(c)); else bad.add(c);
  return { bytes, bad: [...bad] };
}

function put(sim, at, bytes) {
  const p = sim._sim_text_buf() + at;
  sim.HEAPU8.set(bytes.slice(0, 510), p);
  sim.HEAPU8[p + Math.min(bytes.length, 510)] = 0;
}
const ascii = s => [...s].map(c => c.charCodeAt(0));

// Give the simulator a language. A text with the wrong %-codes is left out:
// the firmware would print garbage.
export function apply(sim, lang, map) {
  sim._sim_lang_clear(lang ? PAGES[lang.page] : 0);
  if (!lang) return;
  for (const [en, text] of Object.entries(map)) {
    if (!text || conversions(en).join() !== conversions(text).join()) continue;
    put(sim, 0, ascii(en));
    put(sim, BUF2, encode(text, lang.page).bytes);
    sim._sim_lang_add();
  }
}

// Where an English text is on the screen now, or null.
export function find(sim, en) {
  put(sim, 0, ascii(en));
  const v = sim._sim_lang_find();
  return v < 0 ? null : { x: v & 511, y: v >> 9 & 255, w: v >> 17 & 511 };
}

// Put example values in for the %-codes.
function fill(text, args, map) {
  const a = args ? args.split('\x1f') : [];
  return text.replace(CONV, c => c === '%%' ? '%' : (v => map[v] || v)(a.shift() ?? ''));
}

// row: an entry of texts.json. -> errors, warning (it won't all fit), size
// The simulator must have this language's code page (apply).
export function check(sim, lang, row, text, map) {
  const r = { errors: [], warning: '', size: '' };
  if (!text) return r;
  const need = conversions(row.en), have = conversions(text);
  if (need.join() !== have.join())
    r.errors.push(`must contain ${need.join(' ') || 'no % codes'}${need.length > 1 ? ', in this order' : ''}`);
  const { bad } = encode(text, lang.page);
  if (bad.length) r.errors.push(`no such letter in the font: ${bad.join(' ')}`);
  if (r.errors.length) return r;
  let worst = -Infinity;
  for (const u of row.uses) {
    // u.in: the text is a word inside another one
    const { bytes } = encode(fill(u.in ? map[u.in] || u.in : text, u.args, map), lang.page);
    put(sim, 0, bytes);
    let width = sim._sim_lang_width(u.font);
    // The firmware switches to a smaller font by itself here.
    if (width > u.room && u.alt !== undefined) width = sim._sim_lang_width(u.alt);
    if (u.size && bytes.length >= u.size) r.warning = `${bytes.length} letters, room for ${u.size - 1}`;
    if (width - u.room > worst) { worst = width - u.room; r.size = `${width} of ${u.room} px`; }
  }
  if (worst > 0) r.warning = `${worst} px too wide`;
  return r;
}
