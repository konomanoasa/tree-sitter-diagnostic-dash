import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { test } from "node:test";
import pkg from "../package.json" with { type: "json" };
import { root } from "../scripts/tree-sitter.js";
import config from "../tree-sitter.json" with { type: "json" };

const commandTimeoutMs = 120_000;

test("npm metadata matches the grammar", () => {
  for (const key of ["version", "description", "license"])
    assert.equal(pkg[key], config.metadata[key]);
  assert.equal(pkg.repository, `git+${config.metadata.links.repository}.git`);
});

test("regeneration reproduces the parser and scanner tokens", {
  skip: Boolean(process.env.CI) && process.platform !== "darwin",
}, () => {
  execFileSync(process.execPath, ["scripts/check-generated.js"], {
    cwd: root,
    timeout: commandTimeoutMs,
    stdio: "inherit",
  });
});
