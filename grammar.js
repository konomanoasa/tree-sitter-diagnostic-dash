import tokens from "./src/tokens.json" with { type: "json" };

const tokenNames = new Set();
const scannerSymbols = new Set();
for (const { name, scanner, kind } of tokens) {
  if (
    typeof name !== "string" ||
    !/^_?[a-z][a-z0-9_]*$/.test(name) ||
    typeof scanner !== "string" ||
    !/^[A-Z][A-Z0-9_]*$/.test(scanner) ||
    scanner === "TOKEN_TYPE_COUNT" ||
    tokenNames.has(name) ||
    scannerSymbols.has(scanner) ||
    (kind !== undefined && !["owner", "fault"].includes(kind)) ||
    (kind === "owner" && !/^_begin_[a-z][a-z0-9_]*$/.test(name)) ||
    (kind === "fault" && name.startsWith("_"))
  ) {
    throw new Error(`Invalid or duplicate external token ${name}`);
  }
  tokenNames.add(name);
  scannerSymbols.add(scanner);
}

const owners = tokens
  .filter(({ kind }) => kind === "owner")
  .map(({ name }) => name.slice("_begin_".length));
const faults = tokens
  .filter(({ kind }) => kind === "fault")
  .map(({ name }) => name);

export default grammar({
  name: "diagnostic_dash",
  externals: ($) => tokens.map(({ name }) => $[name]),
  extras: ($) => [$._unmatchable],
  rules: {
    program: ($) =>
      seq(
        $._start,
        repeat(choice($.source, $._owner, $._unowned_issue)),
        $._finish,
      ),
    _unowned_issue: ($) =>
      seq($._unowned, field("unowned_issue", $.syntax_issue)),
    _owner: ($) => choice(...owners.map((name) => $[name])),
    ...Object.fromEntries(
      owners.map((name) => [
        name,
        ($) =>
          seq(
            $[`_begin_${name}`],
            repeat(
              choice(
                $.source,
                $._owner,
                field("issue", $.syntax_issue),
                $._unowned_issue,
              ),
            ),
            $._end_owner,
          ),
      ]),
    ),
    syntax_issue: ($) =>
      seq(
        field("fault", choice(...faults.map((name) => $[name]))),
        optional(field("fragment", $.recovery_fragment)),
        field("boundary", choice($.recovery_resume, $.recovery_eof)),
      ),
    _unmatchable: () => token(seq(/[\s\S]/, /[^\s\S]/)),
  },
});
