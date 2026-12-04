import { spawnSync } from "node:child_process";
import { mkdirSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

import tokens from "../src/tokens.json" with { type: "json" };

export const root = resolve(import.meta.dirname, "..");
export const cli = fileURLToPath(
  new URL(
    process.platform === "win32" ? "tree-sitter.exe" : "tree-sitter",
    import.meta.resolve("tree-sitter-cli/package.json"),
  ),
);
export const libraryName =
  process.platform === "win32" ? "diagnostic_dash.dll" : "diagnostic_dash.so";

export function runTreeSitter(args, options = {}) {
  return spawnSync(cli, args, {
    cwd: root,
    encoding: "utf8",
    env: {
      ...process.env,
      ...(process.platform === "darwin"
        ? { CC: process.env.CC ?? "/opt/homebrew/opt/llvm/bin/clang" }
        : {}),
      NO_COLOR: "1",
    },
    ...options,
  });
}

export function buildParser(output) {
  mkdirSync(dirname(output), { recursive: true });
  const result = runTreeSitter(["build", "--output", output, root]);
  if (result.error) throw result.error;
  if (result.status !== 0)
    throw new Error(result.stderr || result.stdout || "Parser build failed.");
}

const tokenHeader = `/* Generated from tokens.json by npm run generate. */

#ifndef TREE_SITTER_DIAGNOSTIC_DASH_TOKENS_H_
#define TREE_SITTER_DIAGNOSTIC_DASH_TOKENS_H_

enum TokenType {
${tokens.map(({ scanner }) => `  ${scanner},`).join("\n")}
  TOKEN_TYPE_COUNT,
};

#endif
`;

export function generateParsers(outputRoot = root) {
  const src = join(outputRoot, "src");
  mkdirSync(src, { recursive: true });
  const result = runTreeSitter(
    ["generate", join(root, "grammar.js"), "--abi", "latest", "--output", src],
    {
      stdio: "inherit",
    },
  );
  if (result.error) throw result.error;
  if (result.status !== 0) throw new Error("Parser generation failed.");

  writeFileSync(join(src, "tokens.h"), tokenHeader);
}

if (import.meta.main) {
  const args = process.argv.slice(2);
  if (["generate-all", "build-all"].includes(args[0]) && args.length !== 1)
    throw new Error(`Usage: node scripts/tree-sitter.js ${args[0]}`);
  if (args[0] === "build-all") buildParser(join(root, "parsers", libraryName));
  else if (args[0] === "generate-all") generateParsers();
  else {
    const result = runTreeSitter(args, {
      stdio: "inherit",
      cwd: process.cwd(),
    });
    if (result.error) throw result.error;
    process.exitCode = result.status ?? 1;
  }
}
