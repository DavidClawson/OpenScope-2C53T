// The browser build without a browser, for test_sim.py:
//   node render.mjs build/site/sim.js out.rgb [key ...]
// Writes 320x240 RGB, after the same steps shots.c takes.
import { writeFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
const names = ['', 'ch1', 'ch2', 'move', 'select', 'trigger', 'prm', 'auto', 'save', 'menu', 'up', 'down', 'left', 'right', 'ok'];
const [js, out, ...keys] = process.argv.slice(2);
const sim = await (await import(pathToFileURL(resolve(js)))).default();
sim._sim_boot();
const signal = keys[0]?.startsWith('signal=') ? keys.shift().slice(7) : null;
if (signal) sim._sim_signal(+signal);
sim._sim_step(2500);
for (const k of keys) {
  if (!sim._sim_key(names.indexOf(k))) throw new Error(`key '${k}' was not taken`);
  sim._sim_step(150);
}
sim._sim_step(2000);
const p = sim._sim_frame();
writeFileSync(out, sim.HEAPU8.slice(p, p + 320 * 240 * 4).filter((_, i) => i % 4 !== 3));
