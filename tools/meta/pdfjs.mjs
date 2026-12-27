// SPDX-License-Identifier: LGPL-3.0-only
//
// Copyright (C) 2026 Corey Pennycuff
//
// This file is part of Ghoti.io PDF.

// What pdf.js says a file says about itself, and what it finds in the copy
// that had everything taken out.
// usage: node pdfjs.mjs OUTPUT-DIRECTORY LIST   (from the library's directory)
import fs from 'node:fs';
import {createRequire} from 'node:module';

const require = createRequire('/opt/oracle/package.json');
const pdfjs = await import(require.resolve('pdfjs-dist/legacy/build/pdf.mjs'));
const PAGES = 500;
const hex = (s) => s == null ? null : Buffer.from(s, 'utf8').toString('hex');

const INFO = ['Title', 'Author', 'Subject', 'Keywords', 'Creator', 'Producer',
  'CreationDate', 'ModDate', 'Trapped'];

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

async function scripts(doc) {
  const found = [];
  const actions = await doc.getJSActions();
  const entries = actions instanceof Map ? [...actions]
    : Object.entries(actions ?? {});
  for (const [event, list] of entries) {
    for (const script of list) found.push([event, hex(script)]);
  }
  return found;
}

async function attached(doc) {
  const files = await doc.getAttachments();
  const entries = files instanceof Map ? [...files]
    : Object.entries(files ?? {});
  return entries.map(([key, file]) => [hex(key), hex(file.filename),
    file.content ? file.content.length : null]);
}

async function said(doc) {
  const {info} = await doc.getMetadata();
  const out = {count: doc.numPages};
  out.info = INFO.map((key) => {
    const value = info?.[key];
    return hex(typeof value === 'string' ? value
      : value?.name ?? null);
  });
  out.files = await attached(doc);
  out.scripts = await scripts(doc);
  return out;
}

/** What is left in the copy that should hold none of it. */
async function left(doc) {
  const out = {count: doc.numPages};
  const {info, metadata} = await doc.getMetadata();
  out.info = INFO.filter((key) => info?.[key] != null);
  out.xmp = metadata != null;
  out.files = (await attached(doc)).length;
  out.scripts = (await scripts(doc)).length;
  out.xfa = info?.IsXFAPresent === true;
  let pages = 0;
  const kinds = new Set();
  for (let i = 0; i < Math.min(doc.numPages, PAGES); i++) {
    try {
      const page = await doc.getPage(i + 1);
      for (const note of await page.getAnnotations()) {
        if (note.url || note.unsafeUrl) kinds.add('url');
        if (note.actions) kinds.add('script');
        if (note.subtype === 'FileAttachment') kinds.add('file');
        if (note.attachment) kinds.add('file');
      }
      if (await page.getJSActions()) kinds.add('page script');
      page.cleanup();
      pages++;
    } catch {
      // A page that could not be read before either.
    }
  }
  out.pages = pages;
  out.kinds = [...kinds].sort();
  return out;
}

const [directory, listing] = process.argv.slice(2);
const paths = fs.readFileSync(listing, 'utf8').split('\n').filter(Boolean);
for (const [number, path] of paths.entries()) {
  const out = {};
  try {
    Object.assign(out, await load(path, said));
  } catch (error) {
    out.error = String(error.message ?? error).slice(0, 200);
  }
  const clean = `${directory}/${number}.clean.pdf`;
  if (fs.existsSync(clean)) {
    try {
      out.clean = await load(clean, left);
    } catch (error) {
      out.clean = {error: String(error.message ?? error).slice(0, 200)};
    }
  }
  fs.writeFileSync(`${directory}/${number}.pdfjs.json`, JSON.stringify(out));
}
