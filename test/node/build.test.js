import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import {
  copyFileSync,
  mkdtempSync,
  realpathSync,
  rmSync,
  writeFileSync,
} from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { root } from "../../scripts/tree-sitter.js";

const buildTimeoutMs = 120_000;

test("a clean consumer installs the npm tarball and reads a missing redirection target fault", (context) => {
  const directory = mkdtempSync(join(tmpdir(), "dash-node-"));
  context.after(() => rmSync(directory, { recursive: true, force: true }));
  const env = { ...process.env };
  delete env.NODE_TEST_CONTEXT;
  const options = { cwd: root, timeout: buildTimeoutMs, env };
  const npm = process.env.npm_execpath;
  assert.ok(npm, "Run with npm exec -- node --test test/node/build.test.js");
  const [archive] = Object.values(
    JSON.parse(
      execFileSync(
        process.execPath,
        [
          npm,
          "pack",
          "--json",
          "--ignore-scripts",
          "--pack-destination",
          directory,
        ],
        { ...options, encoding: "utf8" },
      ),
    ),
  );
  const archivePath = realpathSync(join(directory, archive.filename));
  writeFileSync(
    join(directory, "package.json"),
    JSON.stringify({
      private: true,
      type: "module",
      allowScripts: {
        "tree-sitter": true,
        [`file:${archivePath.replaceAll("\\", "/")}`]: true,
      },
    }),
  );
  execFileSync(
    process.execPath,
    [npm, "install", "--no-audit", "--no-fund", archivePath],
    { ...options, cwd: directory },
  );
  copyFileSync(
    join(root, "test/bindings.test.js"),
    join(directory, "bindings.test.js"),
  );
  execFileSync(process.execPath, ["--test", "bindings.test.js"], {
    ...options,
    cwd: directory,
  });
});
