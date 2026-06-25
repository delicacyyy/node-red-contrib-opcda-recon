"use strict";

const {
  assertExports,
  loadAddon
} = require("./native-test-utils");

let addon;
try {
  addon = loadAddon().addon;
  assertExports(addon);
} catch (error) {
  console.error(error && error.message ? error.message : String(error));
  process.exit(1);
}

console.log(`exports: ${Object.keys(addon).sort().join(", ")}`);
