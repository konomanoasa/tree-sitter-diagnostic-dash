import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdtempSync, readdirSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { root } from "../../scripts/tree-sitter.js";

const buildTimeoutMs = 120_000;

test("a wheel built from the Python sdist installs with the language capsule and type information", (context) => {
  const directory = mkdtempSync(join(tmpdir(), "dash-python-"));
  context.after(() => rmSync(directory, { recursive: true, force: true }));
  const options = { cwd: root, timeout: buildTimeoutMs };
  const output = join(directory, "dist");
  execFileSync("uv", ["build", "--no-sources", "--out-dir", output, root], {
    ...options,
    cwd: directory,
  });
  const archives = readdirSync(output).filter(
    (file) => file.endsWith(".whl") || file.endsWith(".tar.gz"),
  );
  assert.equal(archives.length, 2);
  const wheel = archives.find((file) => file.endsWith(".whl"));
  assert.ok(wheel);
  execFileSync(
    "uv",
    [
      "run",
      "--no-sync",
      "twine",
      "check",
      "--strict",
      ...archives.map((file) => join(output, file)),
    ],
    options,
  );
  const environment = join(directory, "environment");
  execFileSync("uv", ["sync", "--locked", "--no-install-project"], {
    ...options,
    env: {
      ...process.env,
      UV_PROJECT_ENVIRONMENT: environment,
    },
  });
  const python = join(
    environment,
    process.platform === "win32" ? "Scripts/python.exe" : "bin/python",
  );
  execFileSync(
    "uv",
    ["pip", "install", "--python", python, join(output, wheel)],
    { ...options, cwd: directory },
  );
  execFileSync(python, ["-I", join(root, "test/bindings.test.py")], {
    ...options,
    cwd: directory,
  });
  execFileSync(
    python,
    [
      "-I",
      "-c",
      [
        "from importlib.resources import files",
        "package = files('tree_sitter_diagnostic_dash')",
        "assert package.joinpath('binding.pyi').is_file() and package.joinpath('py.typed').is_file()",
      ].join("\n"),
    ],
    { ...options, cwd: directory },
  );
});
