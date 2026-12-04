const branchDepths = [64, 256, 1024];
const backquoteLineCounts = [128, 1024, 4096];

export const workloads = [];
for (const closed of [true, false]) {
  const state = closed ? "closed" : "unfinished";
  workloads.push(
    {
      name: `${state} branches`,
      expectedFaults: closed ? [] : ["fi_gap"],
      samples: branchDepths.map((count) => ({
        count,
        source: `${"if :; then ".repeat(count)}:;${closed ? " fi;".repeat(count) : ""}`,
      })),
    },
    {
      name: `${state} backquote`,
      expectedFaults: closed ? [] : ["backquote_gap"],
      samples: backquoteLineCounts.map((count) => ({
        count,
        source: `: \`${"echo x\n".repeat(count)}${closed ? "`" : ""}`,
      })),
    },
  );
}
