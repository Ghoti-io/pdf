// SPDX-License-Identifier: LGPL-3.0-only
//
// Copyright (C) 2026 Corey Pennycuff
//
// This file is part of Ghoti.io PDF.

// What pdf.js says of the annotations of a file, and of the ones added to it.
// usage: node pdfjs.mjs OUTPUT-DIRECTORY LIST   (from the library's directory)
import {execFile} from 'node:child_process';
import fs from 'node:fs';
import {createRequire} from 'node:module';

const require = createRequire('/opt/oracle/package.json');
const pdfjs = await import(require.resolve('pdfjs-dist/legacy/build/pdf.mjs'));
const PAGES = 500;
const hex = (s) => s == null ? null : Buffer.from(s, 'utf8').toString('hex');


async function load(path, use) {
  const task = pdfjs.getDocument({data: new Uint8Array(fs.readFileSync(path)),
    useSystemFonts: false, verbosity: 0, stopAtErrors: false});
  let timer;
  try {
    return await Promise.race([task.promise.then(use),
      new Promise((_, no) => {
        timer = setTimeout(() => no(new Error('time')), 20000);
      })]);
  } finally {
    clearTimeout(timer);
    await task.destroy();
  }
}

async function read(doc, pages) {
  const found = [];
  for (let i = 0; i < Math.min(doc.numPages, pages); i++) {
    try {
      const page = await doc.getPage(i + 1);
      found.push((await page.getAnnotations()).map((a) => ({
        id: a.id,
        subtype: hex(a.subtype ?? null),
        rect: a.rect ?? null,
        contents: hex(a.contentsObj?.str ?? null),
        title: hex(a.titleObj?.str ?? null),
        url: hex(a.unsafeUrl ?? null),
        file: hex(a.file?.filename ?? a.attachment?.filename ?? null),
      })));
      page.cleanup();
    } catch {
      found.push(null);
    }
  }
  return found;
}

async function one(path, number, directory) {
  const out = {};
  try {
    out.pages = await load(path, (doc) => read(doc, PAGES));
  } catch (error) {
    out.error = String(error.message ?? error).slice(0, 200);
  }
  const made = `${directory}/${number}.made.pdf`;
  if (fs.existsSync(made)) {
    try {
      out.made = await load(made, (doc) => read(doc, 1));
    } catch (error) {
      out.made = null;
      out.madeError = String(error.message ?? error).slice(0, 200);
    }
  }
  fs.writeFileSync(`${directory}/${number}.pdfjs.json`, JSON.stringify(out));
}

// Each file in a process of its own: pdf.js can loop without ever yielding,
// which no timer inside the process gets to interrupt.
async function all(directory, listing) {
  const paths = fs.readFileSync(listing, 'utf8').split('\n').filter(Boolean);
  let next = 0;
  async function worker() {
    while (next < paths.length) {
      const number = next++;
      const result = `${directory}/${number}.pdfjs.json`;
      fs.rmSync(result, {force: true});
      await new Promise((done) => execFile(process.execPath,
        [process.argv[1], '--one', paths[number], String(number), directory],
        {timeout: 30000, killSignal: 'SIGKILL'}, () => done()));
      if (!fs.existsSync(result)) {
        fs.writeFileSync(result, JSON.stringify({hung: true}));
      }
    }
  }
  await Promise.all([worker(), worker(), worker(), worker()]);
}

const args = process.argv.slice(2);
if (args[0] === '--one') {
  await one(args[1], Number(args[2]), args[3]);
  process.exit(0);
}
await all(args[0], args[1]);
