import { execFileSync } from "node:child_process";
import { mkdirSync, mkdtempSync, readdirSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { root } from "../../scripts/tree-sitter.js";

const buildTimeoutMs = 120_000;

test("the Cargo archive builds the public language and node metadata independently", (context) => {
  const directory = mkdtempSync(join(tmpdir(), "rust-dist-"));
  context.after(() => rmSync(directory, { recursive: true, force: true }));
  const options = { cwd: root, timeout: buildTimeoutMs };
  execFileSync(
    "cargo",
    [
      "package",
      "--locked",
      "--allow-dirty",
      "--no-verify",
      "--target-dir",
      directory,
    ],
    options,
  );
  const archives = join(directory, "package");
  const archive = readdirSync(archives).find((file) => file.endsWith(".crate"));
  if (!archive) throw new Error("Cargo did not produce an archive");
  const extracted = join(directory, "source");
  mkdirSync(extracted);
  execFileSync(
    "tar",
    ["-xf", join(archives, archive), "-C", extracted],
    options,
  );
  execFileSync("cargo", ["test", "--locked", "--test", "bindings"], {
    ...options,
    cwd: join(extracted, archive.slice(0, -6)),
  });
});
