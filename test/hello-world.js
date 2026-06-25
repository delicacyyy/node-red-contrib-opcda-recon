"use strict";

const assert = require("assert/strict");

const {
  loadAddon
} = require("./native-test-utils");

const input = process.argv[2];

if (input === undefined) {
  console.error("Usage: node test/hello-world.js <text>");
  console.error("Example: node test/hello-world.js xxx");
  process.exit(2);
}

const { addon } = loadAddon();
const actual = addon.helloWorld(input);
const expected = `Hello World ${input}`;

assert.equal(actual, expected);
console.log(`ok - helloWorld(${JSON.stringify(input)}) returned ${JSON.stringify(actual)}`);
