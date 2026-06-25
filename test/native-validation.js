"use strict";

const {
  assertExports,
  assertRejectsOrThrows,
  loadAddon,
  runTests
} = require("./native-test-utils");

const { addon } = loadAddon();
const dummyConnection = { host: "127.0.0.1" };

const tests = [
  {
    name: "exports expected native functions",
    fn: () => assertExports(addon)
  },
  {
    name: "helloWorld returns runtime string",
    fn: () => {
      const value = addon.helloWorld("validation");
      if (value !== "Hello World validation") {
        throw new Error(`unexpected helloWorld result: ${value}`);
      }
    }
  },
  {
    name: "helloWorld requires one argument",
    fn: () => assertRejectsOrThrows(
      "helloWorld missing argument",
      () => addon.helloWorld(),
      /helloWorld expects exactly one string argument/
    )
  },
  {
    name: "helloWorld requires string argument",
    fn: () => assertRejectsOrThrows(
      "helloWorld non-string argument",
      () => addon.helloWorld(123),
      /helloWorld argument must be a string/
    )
  },
  {
    name: "validateConnection requires connection argument",
    fn: () => assertRejectsOrThrows(
      "validateConnection missing connection",
      () => addon.validateConnection(),
      /connection argument is required/
    )
  },
  {
    name: "validateConnection requires host",
    fn: () => assertRejectsOrThrows(
      "validateConnection missing host",
      () => addon.validateConnection({}),
      /host is required/
    )
  },
  {
    name: "discover requires host",
    fn: () => assertRejectsOrThrows(
      "discover missing host",
      () => addon.discover({}),
      /host is required/
    )
  },
  {
    name: "status requires progId argument",
    fn: () => assertRejectsOrThrows(
      "status missing progId",
      () => addon.status(dummyConnection),
      /progId argument is required/
    )
  },
  {
    name: "browse requires request argument",
    fn: () => assertRejectsOrThrows(
      "browse missing request",
      () => addon.browse(dummyConnection),
      /request argument is required/
    )
  },
  {
    name: "browse requires progId",
    fn: () => assertRejectsOrThrows(
      "browse missing progId",
      () => addon.browse(dummyConnection, {}),
      /progId is required/
    )
  },
  {
    name: "browsePage requires progId",
    fn: () => assertRejectsOrThrows(
      "browsePage missing progId",
      () => addon.browsePage(dummyConnection, {}),
      /progId is required/
    )
  },
  {
    name: "read requires itemId",
    fn: () => assertRejectsOrThrows(
      "read missing itemId",
      () => addon.read(dummyConnection, { progId: "dummy" }),
      /itemId is required/
    )
  },
  {
    name: "read rejects invalid mode",
    fn: () => assertRejectsOrThrows(
      "read invalid mode",
      () => addon.read(dummyConnection, { progId: "dummy", itemId: "dummy", mode: "bogus" }),
      /mode must be sync or async/
    )
  },
  {
    name: "readBatch requires itemIds",
    fn: () => assertRejectsOrThrows(
      "readBatch missing itemIds",
      () => addon.readBatch(dummyConnection, { progId: "dummy" }),
      /itemIds is required/
    )
  },
  {
    name: "readBatch itemIds must be array",
    fn: () => assertRejectsOrThrows(
      "readBatch non-array itemIds",
      () => addon.readBatch(dummyConnection, { progId: "dummy", itemIds: "dummy" }),
      /itemIds must be an array of strings/
    )
  },
  {
    name: "readBatch itemIds must contain only strings",
    fn: () => assertRejectsOrThrows(
      "readBatch non-string itemIds",
      () => addon.readBatch(dummyConnection, { progId: "dummy", itemIds: [123] }),
      /itemIds must be an array of strings/
    )
  },
  {
    name: "readBatch itemIds must contain at least one non-empty item",
    fn: () => assertRejectsOrThrows(
      "readBatch empty itemIds",
      () => addon.readBatch(dummyConnection, { progId: "dummy", itemIds: [""] }),
      /itemIds must contain at least one item/
    )
  },
  {
    name: "write requires valid mode",
    fn: () => assertRejectsOrThrows(
      "write invalid mode",
      () => addon.write(dummyConnection, {
        progId: "dummy",
        itemId: "dummy",
        mode: "bogus",
        type: "i4",
        value: 1,
        allowWrite: true
      }),
      /mode must be sync or async/
    )
  },
  {
    name: "write requires type",
    fn: () => assertRejectsOrThrows(
      "write missing type",
      () => addon.write(dummyConnection, {
        progId: "dummy",
        itemId: "dummy",
        value: 1,
        allowWrite: true
      }),
      /type is required/
    )
  },
  {
    name: "write requires value",
    fn: () => assertRejectsOrThrows(
      "write missing value",
      () => addon.write(dummyConnection, {
        progId: "dummy",
        itemId: "dummy",
        type: "i4",
        allowWrite: true
      }),
      /value is required/
    )
  },
  {
    name: "write safety guard rejects without allowWrite",
    fn: () => assertRejectsOrThrows(
      "write allowWrite guard",
      () => addon.write(dummyConnection, {
        progId: "dummy",
        itemId: "dummy",
        type: "i4",
        value: 1
      }),
      /write rejected: allowWrite must be true/
    )
  },
  {
    name: "subscribe requires callback argument",
    fn: () => assertRejectsOrThrows(
      "subscribe missing callback",
      () => addon.subscribe(dummyConnection, { progId: "dummy", itemIds: ["dummy"] }),
      /connection, request, and callback arguments are required/
    )
  },
  {
    name: "subscribe callback must be a function",
    fn: () => assertRejectsOrThrows(
      "subscribe non-function callback",
      () => addon.subscribe(dummyConnection, { progId: "dummy", itemIds: ["dummy"] }, {}),
      /callback argument must be a function/
    )
  },
  {
    name: "subscribe requires itemIds",
    fn: () => assertRejectsOrThrows(
      "subscribe missing itemIds",
      () => addon.subscribe(dummyConnection, { progId: "dummy" }, () => {}),
      /itemIds is required/
    )
  }
];

runTests(tests);
