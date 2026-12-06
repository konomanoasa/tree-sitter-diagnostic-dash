import assert from "node:assert/strict";
import {
  appendFileSync,
  cpSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  rmSync,
} from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { root } from "../scripts/tree-sitter.js";
import {
  assertArchiveGrammars,
  checkGenerated,
  configuration,
  referencePlatform,
  unpackNpmArchive,
} from "./support/build.js";

test("npm metadata matches the grammar and license", {
  skip: !referencePlatform,
}, () => {
  const pkg = JSON.parse(readFileSync(join(root, "package.json"), "utf8"));
  const lock = JSON.parse(
    readFileSync(join(root, "package-lock.json"), "utf8"),
  );
  const { metadata } = configuration;
  assert.equal(pkg.name, "@konomanoasa/tree-sitter-diagnostic-dash");
  for (const key of ["version", "description", "license"])
    assert.equal(pkg[key], metadata[key], key);
  assert.equal(pkg.repository, `git+${metadata.links.repository}.git`);
  assert.equal(lock.packages[""].name, pkg.name);
  assert.equal(lock.packages[""].version, pkg.version);
  assert.ok(
    readFileSync(join(root, "LICENSE"), "utf8").startsWith(
      `${pkg.license} License`,
    ),
  );
});

test("generation reports stale and missing files without rewriting them", {
  skip: !referencePlatform,
}, () => {
  const cache = join(root, "node_modules", ".cache");
  mkdirSync(cache, { recursive: true });
  const directory = mkdtempSync(join(cache, "generated-check-"));
  try {
    const paths = new Set(["package.json", "scripts", "tree-sitter.json"]);
    for (const { path, "external-files": files } of configuration.grammars) {
      paths.add(join(path, "grammar.js"));
      paths.add(join(path, "src"));
      for (const file of files ?? []) paths.add(file);
    }
    for (const path of paths)
      cpSync(join(root, path), join(directory, path), { recursive: true });

    checkGenerated(directory, 0);
    const staleFiles = configuration.grammars.map(({ path }) =>
      join(path, "src", "node-types.json"),
    );
    const missingFiles = configuration.grammars.map(({ path }) =>
      join(path, "src", "parser.c"),
    );
    for (const file of staleFiles) appendFileSync(join(directory, file), "\n");
    for (const file of missingFiles) rmSync(join(directory, file));

    const diagnostic = checkGenerated(directory, 1);
    for (const file of staleFiles) {
      assert.ok(diagnostic.includes(file), diagnostic);
      assert.equal(
        readFileSync(join(directory, file), "utf8"),
        `${readFileSync(join(root, file), "utf8")}\n`,
      );
    }
    for (const file of missingFiles) {
      assert.ok(diagnostic.includes(file), diagnostic);
      assert.equal(existsSync(join(directory, file)), false);
    }
  } finally {
    rmSync(directory, { recursive: true, force: true });
  }
});

test("npm archives contain reproducible grammars for every language", () => {
  const directory = mkdtempSync(join(tmpdir(), "grammar-dist-"));
  try {
    const source = unpackNpmArchive(directory);
    assertArchiveGrammars(source, directory);
  } finally {
    rmSync(directory, { recursive: true, force: true });
  }
});
