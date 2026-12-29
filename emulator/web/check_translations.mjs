// Check translations/*.json against the built simulator:
//   make all && node check_translations.mjs [code ...]
// Fails on a broken file, wrong %-codes, or a letter the fonts don't have.
// Lists texts that are too wide, and entries the firmware no longer uses.
import { readFileSync, existsSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { apply, check } from './lang.js';
const here = new URL('.', import.meta.url);
const json = p => JSON.parse(readFileSync(fileURLToPath(new URL(p, here)), 'utf8'));
const createSim = (await import(new URL('build/site/sim.js', here))).default;
const KEYS = ['', 'ch1', 'ch2', 'move', 'select', 'trigger', 'prm', 'auto', 'save', 'menu', 'up', 'down', 'left', 'right', 'ok', 'power', 'menu-hold'];
const texts = json('build/site/texts.json'), rows = new Map(texts.map(t => [t.en, t]));
const screens = json('screens.json'), dir = '../../translations/';
const only = process.argv.slice(2);
let failed = 0;

async function screen(lang, map, keys) {
  const sim = await createSim();
  sim._sim_boot();
  apply(sim, lang, map);
  sim._sim_step(2500);
  for (const k of keys.split(' ').filter(Boolean)) { sim._sim_key(KEYS.indexOf(k)); sim._sim_step(150); }
  sim._sim_step(1500);
  const p = sim._sim_frame();
  return Buffer.from(sim.HEAPU8.slice(p, p + 320 * 240 * 4));
}

for (const lang of json(dir + 'languages.json')) {
  if (only.length && !only.includes(lang.code)) continue;
  if (!existsSync(fileURLToPath(new URL(`${dir}${lang.code}.json`, here)))) { console.log(`     ${lang.code}: not started`); continue; }
  const errors = [], notes = [];
  let map = {};
  try { map = json(`${dir}${lang.code}.json`); } catch (e) { errors.push(e.message); }
  const sim = await createSim();
  sim._sim_boot();
  apply(sim, lang, map);
  for (const [en, text] of Object.entries(map)) {
    if (typeof text !== 'string') { errors.push(`"${en}": not a text`); continue; }
    const row = rows.get(en);
    if (!row) notes.push(`"${en}" is not in the firmware any more`);
    const r = check(sim, lang, row ?? { en, uses: [] }, text, map);
    errors.push(...r.errors.map(e => `"${text}": ${e}`));
    if (r.warning) notes.push(`"${text}" for "${en}": ${r.warning}`);
  }
  if (!errors.length) {
    let same = 0;
    for (const s of screens) same += (await screen(lang, map, s.keys)).equals(await screen(null, {}, s.keys));
    if (Object.keys(map).length > 100 && same) errors.push(`${same} demo screens are still all English`);
  }
  const done = texts.filter(t => map[t.en]).length;
  console.log(`${errors.length ? 'FAIL' : 'ok  '} ${lang.code}: ${done} of ${texts.length} texts`);
  for (const e of errors) console.log(`       ${e}`);
  for (const n of notes) console.log(`     - ${n}`);
  failed += errors.length > 0;
}
process.exit(failed ? 1 : 0);
