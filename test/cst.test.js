import assert from "node:assert/strict";
import { test } from "node:test";
import nodeTypes from "../src/node-types.json" with { type: "json" };
import { assertCstSourceContract, parseCst } from "./support/cst.js";
import { parse } from "./support/parser.js";
import cases from "./support/parser-cases.json" with { type: "json" };

test("CST decoding retains UTF-8 ranges, direct fields and issue fragments", () => {
  const source = "é)\n";
  const output = [
    "0:0 - 1:0   program",
    "0:0 - 0:2     source `é`",
    "0:2 - 1:0     unowned_issue: syntax_issue",
    "0:2 - 0:3       fault: unexpected_token `)`",
    "0:3 - 1:0       fragment: recovery_fragment",
    "1:0 - 1:0       boundary: recovery_resume",
  ].join("\n");
  const actual = parseCst(output, source);
  assert.deepEqual(actual, {
    hasError: false,
    issues: [
      {
        owner: null,
        range: [2, 4],
        fault: { kind: "unexpected_token", range: [2, 3] },
        boundary: { kind: "recovery_resume", range: [4, 4] },
        fragments: [[3, 4]],
      },
    ],
    native: [],
    tree: {
      kind: "program",
      field: null,
      range: [0, 4],
      children: [
        { kind: "source", field: null, range: [0, 2], children: [] },
        {
          kind: "syntax_issue",
          field: "unowned_issue",
          range: [2, 4],
          children: [
            {
              kind: "unexpected_token",
              field: "fault",
              range: [2, 3],
              children: [],
            },
            {
              kind: "recovery_fragment",
              field: "fragment",
              range: [3, 4],
              children: [],
            },
            {
              kind: "recovery_resume",
              field: "boundary",
              range: [4, 4],
              children: [],
            },
          ],
        },
      ],
    },
  });
  assertCstSourceContract(actual.tree, source);
});

test("every public fault has an explicit CST expectation", () => {
  const faults = nodeTypes.find((node) => node.type === "syntax_issue")?.fields
    ?.fault?.types;
  assert.ok(faults);
  const covered = new Set(
    cases.flatMap((fixture) =>
      (fixture.expected ?? []).flatMap((issue) =>
        issue.fault ? [issue.fault.kind] : [],
      ),
    ),
  );
  assert.deepEqual([...covered].sort(), faults.map((node) => node.type).sort());
});

test("an initial BOM is excluded while later multibyte source is preserved", () => {
  const source = "\uFEFFecho 犬\n";
  const actual = parse(source);
  assert.deepEqual(actual.tree.range, [3, Buffer.byteLength(source)]);
  assert.deepEqual(actual.issues, []);
});
