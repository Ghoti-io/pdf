// SPDX-License-Identifier: LGPL-3.0-only
//
// Copyright (C) 2026 Corey Pennycuff
//
// This file is part of Ghoti.io PDF.

// How much of a file pdf.js fetches, asking by ranges, to draw its first page:
// of each file `make linear` wrote, and of the one it was made from.
// usage: node ranges.mjs LINEAR-DIRECTORY   (from the library's directory)
import fs from 'node:fs';
import {createRequire} from 'node:module';

const require = createRequire('/opt/oracle/package.json');
const pdfjs = await import(require.resolve('pdfjs-dist/legacy/build/pdf.mjs'));
// Smaller files are fetched whole, whatever they are.
const LEAST = 1 << 18;
const CHUNK = 1 << 14;

async function fetched(path) {
  const data = fs.readFileSync(path);
  let asked = 0;
  const transport = new pdfjs.PDFDataRangeTransport(data.length, null);
  transport.requestDataRange = (begin, end) => {
    asked += end - begin;
    setImmediate(() => transport.onDataRange(begin,
      new Uint8Array(data.subarray(begin, end))));
  };
  const task = pdfjs.getDocument({range: transport, rangeChunkSize: CHUNK,
    disableAutoFetch: true, disableStream: true, verbosity: 0});
  const timer = setTimeout(() => task.destroy(), 20000);
  try {
    const doc = await task.promise;
    const page = await doc.getPage(1);
    await page.getOperatorList();
    return asked / data.length;
  } catch {
    return null;
  } finally {
    clearTimeout(timer);
    await task.destroy();
  }
}

const directory = process.argv[2];
const lines = (name) => fs.readFileSync(`${directory}/${name}`, 'utf8')
  .split('\n').filter(Boolean);
const originals = lines('originals');
const rewritten = lines('rewritten');
const sums = {plain: 0, linear: 0};
let files = 0, less = 0, more = 0;
for (let i = 0; i < originals.length; i++) {
  if (fs.statSync(originals[i]).size < LEAST) continue;
  const plain = await fetched(originals[i]);
  const linear = await fetched(rewritten[i]);
  if (plain === null || linear === null) continue;
  files++;
  sums.plain += plain;
  sums.linear += linear;
  less += linear < plain - 0.02;
  more += linear > plain + 0.02;
}
const percent = (sum) => (100 * sum / files).toFixed(0);
console.log(`ranges: ${files} files of ${LEAST >> 10} KiB or more; for the ` +
  `first page pdf.js fetches ${percent(sums.linear)}% of a linearized one ` +
  `and ${percent(sums.plain)}% of its source; less of ${less}, more of ` +
  `${more}`);
process.exit(0);
