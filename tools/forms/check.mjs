// SPDX-License-Identifier: LGPL-3.0-only
//
// Copyright (C) 2026 Corey Pennycuff
//
// This file is part of Ghoti.io PDF.

// Ask pdf.js what the filled forms hold.  Usage: check.mjs DIR EXPECTED; the
// rules are check.py's, and EXPECTED's lines for pdf.js are read here.
import fs from 'node:fs';
import {createRequire} from 'node:module';

const require = createRequire('/opt/oracle/package.json');
const pdfjs = await import(require.resolve('pdfjs-dist/legacy/build/pdf.mjs'));
const [directory, expectedPath] = process.argv.slice(2);
const text = (s) => Buffer.from(s, 'hex').toString('utf8');
const lines = (path) => fs.readFileSync(path, 'utf8').split('\n')
  .filter((line) => line && !line.startsWith('#'));
const expected = new Map(lines(expectedPath).map((line) => line.split('\t'))
  .filter((p) => p[0] === 'pdfjs').map((p) => [`${p[1]}\t${p[2]}`, false]));

// pdf.js may give a line ending as it was, or as a newline.
const plain = (s) => String(s ?? '').replace(/\r\n?/g, '\n');
let agree = 0, missing = 0, unexpected = 0, forms = 0;
for (const line of lines(`${directory}/files`)) {
  const [number, source] = line.split('\t');
  const name = source.split('/').pop();
  forms++;
  const task = pdfjs.getDocument({
    data: new Uint8Array(fs.readFileSync(`${directory}/${number}.pdf`)),
    verbosity: 0,
  });
  try {
    const told = await (await task.promise).getFieldObjects() ?? {};
    for (const row of lines(`${directory}/${number}.tsv`)) {
      const [kind, field, ...all] = row.split('\t');
      const hexed = all.filter((p) => !p.startsWith('='));
      const exported = all.filter((p) => p.startsWith('='))
        .map((p) => plain(text(p.slice(1))));
      const values = hexed.map(text).map(plain);
      const full = text(field);
      const objects = ((told instanceof Map ? told.get(full) : told[full]) ??
        []).filter((o) => o.type);
      if (!objects.length) {
        missing++;
      }
      // For a button pdf.js tells each widget what it shows, on or `Off`, and
      // may tell the option's export value for the state.  Of a list's
      // choices it tells only the first.
      const button = kind === '2' || kind === '3';
      const equals = (o) => {
        const value = [o.value].flat().map(plain);
        if (button) {
          return value.length === 1 &&
            (value[0] === values[0] || exported.includes(value[0]));
        }
        const count = kind === '6' && value.length === 1 ? 1 : values.length;
        return value.length === count &&
          value.every((v, i) => v === values[i]);
      };
      const same = objects.length &&
        (button ? objects.some(equals) : objects.every(equals));
      if (same) {
        agree++;
        continue;
      }
      const key = `${name}\t${full}`;
      if (expected.has(key)) {
        expected.set(key, true);
      } else {
        unexpected++;
        console.log(`NEW\tpdfjs\t${key}\t${kind}\t${JSON.stringify(values)}\t` +
          JSON.stringify(objects.map((o) => o.value)));
      }
    }
  } catch (error) {
    unexpected++;
    console.log(`FAILED\tpdfjs\t${source}\t${error.message}`);
  }
  await task.destroy();
}
let stale = 0;
for (const [key, seen] of expected) {
  if (!seen) {
    stale++;
    console.log(`GONE\tpdfjs\t${key}`);
  }
}
console.log(`forms-check: ${forms} forms; pdfjs agrees on ${agree} fields and ` +
  `does not list ${missing}; ${unexpected} unexpected, ${stale} stale`);
process.exit(unexpected || stale || !forms ? 1 : 0);
