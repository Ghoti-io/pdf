// SPDX-License-Identifier: LGPL-3.0-only
//
// Copyright (C) 2026 Corey Pennycuff
//
// This file is part of Ghoti.io PDF.

// What pdf.js says of each file of a list, in the shape dump.c writes.
// usage: node pdfjs.mjs OUTPUT-DIRECTORY LIST   (from the library's directory)
import fs from 'node:fs';
import {createRequire} from 'node:module';

const require = createRequire('/opt/oracle/package.json');
const pdfjs = await import(require.resolve('pdfjs-dist/legacy/build/pdf.mjs'));
const PAGES = 500, ENTRIES = 3000;
const hex = (s) => Buffer.from(s ?? '', 'utf8').toString('hex');

async function pageOf(doc, dest) {
  try {
    if (typeof dest === 'string') dest = await doc.getDestination(dest);
    if (!Array.isArray(dest)) return null;
    const first = dest[0];
    if (Number.isInteger(first)) {
      return first >= 0 && first < doc.numPages ? first : null;
    }
    return first ? await doc.getPageIndex(first) : null;
  } catch {
    return null;
  }
}

async function one(path, task) {
  const out = {};
  const doc = await task.promise;
  out.count = doc.numPages;
  out.page = [];
  out.widgets = [];
  out.links = [];
  out.tags = [];
  let budget = ENTRIES;
  const structure = (node) => node.type ? 'c' :
    [node.role, --budget > 0 ? (node.children ?? []).map(structure) : []];
  for (let i = 0; i < Math.min(doc.numPages, PAGES); i++) {
    try {
      const page = await doc.getPage(i + 1);
      out.page.push([page.view, ((page.rotate % 360) + 360) % 360,
        page.userUnit]);
      const widgets = [];
      const links = [];
      for (const note of (await page.getAnnotations()).slice(0, ENTRIES)) {
        if (note.subtype === 'Widget') widgets.push(hex(note.fieldName));
        if (note.subtype === 'Link') {
          links.push(await pageOf(doc, note.dest));
        }
      }
      out.widgets.push(widgets);
      out.links.push(links);
      budget = ENTRIES;
      const tree = await page.getStructTree();
      out.tags.push(tree ? (tree.children ?? []).map(structure) : []);
      page.cleanup();
    } catch {
      out.page.push(null);
    }
  }
  const labels = await doc.getPageLabels();
  out.labels = labels && labels.slice(0, PAGES).map(hex);
  out.outline = [];
  const walk = async (items, level) => {
    for (const item of items ?? []) {
      if (out.outline.length >= ENTRIES) return;
      out.outline.push([level, hex(item.title),
        await pageOf(doc, item.dest)]);
      await walk(item.items, level + 1);
    }
  };
  await walk(await doc.getOutline(), 0);
  out.named = [];
  const named = await doc.getDestinations();
  const entries = named instanceof Map ? [...named] : Object.entries(named);
  for (const [name, dest] of entries.slice(0, ENTRIES)) {
    out.named.push([hex(name), await pageOf(doc, dest)]);
  }
  // Newer pdf.js answers these with a Map, older with an object.
  const plainly = (m) => m instanceof Map ? Object.fromEntries(m) : {...m};
  const opened = plainly(await doc.getOpenAction());
  out.open = opened.dest ? await pageOf(doc, opened.dest) : null;
  out.viewer = plainly(await doc.getViewerPreferences());
  const {metadata} = await doc.getMetadata();
  out.xmp = metadata ? hex(metadata.getRaw()) : null;
  out.layers = [];
  const config = await doc.getOptionalContentConfig();
  for (const [id, group] of config ?? []) {
    out.layers.push([id, hex(group.name), group.visible]);
  }
  return out;
}

const [directory, listing] = process.argv.slice(2);
const paths = fs.readFileSync(listing, 'utf8').split('\n').filter(Boolean);
for (let number = 0; number < paths.length; number++) {
  const task = pdfjs.getDocument({
    data: new Uint8Array(fs.readFileSync(paths[number])),
    verbosity: 0, useSystemFonts: false, disableFontFace: true,
    stopAtErrors: false,
  });
  let timer;
  let out;
  try {
    out = await Promise.race([one(paths[number], task),
      new Promise((_, no) => { timer = setTimeout(no, 30000, new Error()); })]);
  } catch {
    out = {refused: true};
  }
  clearTimeout(timer);
  fs.writeFileSync(`${directory}/${number}.pdfjs.json`, JSON.stringify(out));
  await task.destroy().catch(() => {});
}
process.exit(0);
