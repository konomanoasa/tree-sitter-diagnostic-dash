import assert from "node:assert/strict";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { after, before } from "node:test";
import {
  buildParser,
  libraryName,
  runTreeSitter,
} from "../../scripts/tree-sitter.js";
import { assertCstSourceContract, parseCst } from "./cst.js";

const parseTimeoutMs = 10_000;

let directory;
let library;
before(() => {
  directory = mkdtempSync(join(tmpdir(), "diagnostic-dash-"));
  library = join(directory, libraryName);
  buildParser(library);
});
after(() => {
  if (directory) rmSync(directory, { recursive: true, force: true });
});

export function parse(source) {
  const result = runTreeSitter(
    ["parse", "--lib-path", library, "--lang-name", "diagnostic_dash", "--cst"],
    { input: source, timeout: parseTimeoutMs },
  );
  assert.ifError(result.error);
  assert.equal(result.signal, null, result.stderr);
  const actual = parseCst(result.stdout, source);
  assert.equal(result.status, 0, result.stdout + result.stderr);
  assert.equal(actual.hasError, false);
  assert.deepEqual(actual.native, []);
  assertCstSourceContract(actual.tree, source);
  return actual;
}
