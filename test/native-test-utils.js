"use strict";

const assert = require("assert/strict");
const path = require("path");

const addonCandidates = [
  path.join(__dirname, "..", "build", "Release", "opcda_recon.node"),
  path.join(__dirname, "..", "build", "Debug", "opcda_recon.node")
];

const expectedExports = [
  "browse",
  "browsePage",
  "discover",
  "helloWorld",
  "read",
  "readBatch",
  "status",
  "subscribe",
  "validateConnection",
  "write"
];

function messageFromError(error) {
  if (typeof error === "string") {
    return error;
  }
  if (error && typeof error.message === "string") {
    return error.message;
  }
  return String(error);
}

function loadAddon(options = {}) {
  const quiet = options.quiet === true;
  let lastError;
  for (const candidate of addonCandidates) {
    try {
      const addon = require(candidate);
      if (!quiet) {
        console.log(`loaded ${candidate}`);
      }
      return { addon, path: candidate };
    } catch (error) {
      lastError = error;
    }
  }

  const details = lastError ? `\n${messageFromError(lastError)}` : "";
  throw new Error(`Could not load opcda_recon.node. Build the native addon first.${details}`);
}

function assertExports(addon) {
  const missing = expectedExports.filter((name) => typeof addon[name] !== "function");
  assert.deepEqual(missing, [], `Missing native exports: ${missing.join(", ")}`);
}

async function assertRejectsOrThrows(name, action, expectedPattern) {
  let failed = false;
  let message = "";
  try {
    await action();
  } catch (error) {
    failed = true;
    message = messageFromError(error);
  }

  assert.equal(failed, true, `${name} should reject or throw`);
  if (expectedPattern) {
    assert.match(message, expectedPattern, `${name} error mismatch: ${message}`);
  }
}

function envFlag(name) {
  const value = String(process.env[name] || "").trim().toLowerCase();
  return value === "1" || value === "true" || value === "yes" || value === "on";
}

function requiredEnv(names) {
  const missing = names.filter((name) => !String(process.env[name] || "").trim());
  if (missing.length) {
    throw new Error(`Missing required environment variables: ${missing.join(", ")}`);
  }
}

function liveConfigFromEnv() {
  requiredEnv([
    "OPCDA_TEST_HOST",
    "OPCDA_TEST_PROGID",
    "OPCDA_TEST_ITEM1"
  ]);

  const item1 = process.env.OPCDA_TEST_ITEM1;
  const item2 = process.env.OPCDA_TEST_ITEM2 || item1;

  return {
    connection: {
      host: process.env.OPCDA_TEST_HOST,
      domain: process.env.OPCDA_TEST_DOMAIN || "",
      username: process.env.OPCDA_TEST_USERNAME || "",
      password: process.env.OPCDA_TEST_PASSWORD || ""
    },
    progId: process.env.OPCDA_TEST_PROGID,
    item1,
    item2,
    invalidItem: process.env.OPCDA_TEST_INVALID_ITEM || "__opcda_recon_invalid_item_for_test__",
    asyncEnabled: envFlag("OPCDA_TEST_ASYNC"),
    subscribeEnabled: envFlag("OPCDA_TEST_SUBSCRIBE"),
    writeEnabled: envFlag("OPCDA_TEST_WRITE"),
    writeItem: process.env.OPCDA_TEST_WRITE_ITEM || "",
    writeType: process.env.OPCDA_TEST_WRITE_TYPE || "i4",
    writeValue: process.env.OPCDA_TEST_WRITE_VALUE || "123"
  };
}

function parseWriteValue(type, raw) {
  if (type === "bool") {
    return /^(1|true|yes|on)$/i.test(String(raw));
  }
  if (type === "string") {
    return String(raw);
  }
  const number = Number(raw);
  assert.equal(Number.isFinite(number), true, `OPCDA_TEST_WRITE_VALUE must be numeric for type ${type}`);
  return number;
}

function assertObject(value, label) {
  assert.equal(value !== null && typeof value === "object" && !Array.isArray(value), true, `${label} must be an object`);
}

function assertArray(value, label) {
  assert.equal(Array.isArray(value), true, `${label} must be an array`);
}

async function runTests(tests) {
  let failures = 0;
  for (const test of tests) {
    try {
      await test.fn();
      console.log(`ok - ${test.name}`);
    } catch (error) {
      ++failures;
      console.error(`not ok - ${test.name}`);
      console.error(messageFromError(error));
      if (error && error.stack) {
        console.error(error.stack);
      }
    }
  }

  if (failures) {
    console.error(`${failures} test(s) failed`);
    process.exitCode = 1;
  } else {
    console.log(`${tests.length} test(s) passed`);
  }
}

function withTimeout(promise, milliseconds, label) {
  let timer;
  const timeout = new Promise((_, reject) => {
    timer = setTimeout(() => reject(new Error(`${label} timed out after ${milliseconds}ms`)), milliseconds);
  });
  return Promise.race([promise, timeout]).finally(() => clearTimeout(timer));
}

module.exports = {
  assert,
  assertArray,
  assertExports,
  assertObject,
  assertRejectsOrThrows,
  envFlag,
  expectedExports,
  liveConfigFromEnv,
  loadAddon,
  messageFromError,
  parseWriteValue,
  runTests,
  withTimeout
};
