// Tree hash in the PROVENANCE.md convention: SHA-256 over sorted
// "relative/path\n" + content + "\n" for every file under the tree.
const { createHash } = require('crypto');
const { readdirSync, readFileSync, statSync } = require('fs');
const { join, relative, resolve } = require('path');

const root = resolve(process.argv[2]);
const skip = new Set(['node_modules', '.git', 'dist']);

function walk(dir, files = []) {
  for (const name of readdirSync(dir)) {
    if (skip.has(name)) continue;
    const path = join(dir, name);
    if (statSync(path).isDirectory()) walk(path, files);
    else files.push(path);
  }
  return files;
}

const files = walk(root)
  .map((path) => ({ rel: relative(root, path).replace(/\\/g, '/'), path }))
  .sort((a, b) => (a.rel < b.rel ? -1 : a.rel > b.rel ? 1 : 0));

const hash = createHash('sha256');
for (const file of files) {
  hash.update(file.rel);
  hash.update('\n');
  hash.update(readFileSync(file.path));
  hash.update('\n');
}
console.log(files.length, hash.digest('hex').toUpperCase());
