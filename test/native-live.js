"use strict";

const {
  assert,
  assertArray,
  assertExports,
  assertObject,
  assertRejectsOrThrows,
  liveConfigFromEnv,
  loadAddon,
  parseWriteValue,
  runTests,
  withTimeout
} = require("./native-test-utils");

let config;
try {
  config = liveConfigFromEnv();
} catch (error) {
  console.error(error.message);
  console.error("");
  console.error("Set at least:");
  console.error("  OPCDA_TEST_HOST");
  console.error("  OPCDA_TEST_PROGID");
  console.error("  OPCDA_TEST_ITEM1");
  console.error("");
  console.error("Optional:");
  console.error("  OPCDA_TEST_DOMAIN");
  console.error("  OPCDA_TEST_USERNAME");
  console.error("  OPCDA_TEST_PASSWORD");
  console.error("  OPCDA_TEST_ITEM2");
  console.error("  OPCDA_TEST_INVALID_ITEM");
  process.exit(2);
}

const { addon } = loadAddon();
const { connection, progId, item1, item2, invalidItem } = config;

function assertBrowsePageShape(result, pageSize) {
  assertObject(result, "browsePage result");
  assert.equal(result.host, connection.host);
  assert.equal(result.progId, progId);
  assert.equal(result.pageSize, pageSize);
  assertArray(result.items, "browsePage.items");
  assertObject(result.cache, "browsePage.cache");
  assert.equal(typeof result.browseMode, "string");
  assert.equal(typeof result.count, "number");
  assert.equal(result.count, result.items.length);
}

const tests = [
  {
    name: "exports expected native functions",
    fn: () => assertExports(addon)
  },
  {
    name: "validateConnection reaches OPCEnum",
    fn: async () => {
      const result = await addon.validateConnection(connection);
      assert.equal(result.valid, true);
      assert.equal(result.host, connection.host);
      assert.equal(typeof result.explicitAuth, "boolean");
    }
  },
  {
    name: "discover lists configured ProgID",
    fn: async () => {
      const result = await addon.discover(connection);
      assert.equal(result.host, connection.host);
      assertArray(result.servers, "discover.servers");
      assert.equal(result.count, result.servers.length);
      assert.equal(
        result.servers.some((server) => server.progId === progId),
        true,
        `${progId} was not returned by discover`
      );
    }
  },
  {
    name: "status reads server status",
    fn: async () => {
      const result = await addon.status(connection, progId);
      assert.equal(result.host, connection.host);
      assert.equal(result.progId, progId);
      assert.equal(typeof result.state, "string");
      assert.equal(typeof result.vendor, "string");
      assert.equal(typeof result.groupCount, "number");
    }
  },
  {
    name: "browse returns a limited item list",
    fn: async () => {
      const result = await addon.browse(connection, { progId, limit: 5 });
      assert.equal(result.host, connection.host);
      assert.equal(result.progId, progId);
      assertArray(result.items, "browse.items");
      assert.equal(result.count, result.items.length);
      assert.equal(result.count <= 5, true);
    }
  },
  {
    name: "browsePage clamps invalid page and pageSize",
    fn: async () => {
      const result = await addon.browsePage(connection, {
        progId,
        page: 0,
        pageSize: 0,
        filter: "",
        refresh: true
      });
      assert.equal(result.page, 1);
      assert.equal(result.pageSize, 100);
      assertBrowsePageShape(result, 100);
    }
  },
  {
    name: "browsePage reuses flat full-list cache across pageSize changes",
    fn: async () => {
      const first = await addon.browsePage(connection, {
        progId,
        page: 1,
        pageSize: 100,
        filter: "",
        refresh: true
      });
      assertBrowsePageShape(first, 100);

      const second = await addon.browsePage(connection, {
        progId,
        page: 1,
        pageSize: 10,
        filter: "",
        refresh: false
      });
      assertBrowsePageShape(second, 10);

      if (first.browseMode === "flat-cache" && second.browseMode === "flat-cache") {
        assert.equal(first.cache.type, "full-list");
        assert.equal(second.cache.type, "full-list");
        assert.equal(second.cache.itemsCached, first.cache.itemsCached);
        assert.equal(second.count <= 10, true);
        assert.equal(second.cache.pagesCached >= first.cache.pagesCached, true);
      } else {
        console.log(`skip flat-cache-specific assertion; modes were ${first.browseMode} and ${second.browseMode}`);
      }
    }
  },
  {
    name: "read sync returns value metadata for item1",
    fn: async () => {
      const result = await addon.read(connection, { progId, itemId: item1, mode: "sync" });
      assert.equal(result.host, connection.host);
      assert.equal(result.progId, progId);
      assert.equal(result.itemId, item1);
      assert.equal(result.mode, "sync");
      assert.equal(result.success, true);
      assert.equal(typeof result.variantType, "string");
      assert.equal(typeof result.qualityRaw, "number");
    }
  },
  {
    name: "read sync rejects invalid item",
    fn: () => assertRejectsOrThrows(
      "read invalid item",
      () => addon.read(connection, { progId, itemId: invalidItem, mode: "sync" }),
      /failed|0x/i
    )
  },
  {
    name: "readBatch preserves order and reports per-item failures",
    fn: async () => {
      const itemIds = item2 === item1
        ? [item1, invalidItem]
        : [item1, item2, invalidItem];
      const result = await addon.readBatch(connection, { progId, itemIds, chunkSize: 500 });
      assert.equal(result.host, connection.host);
      assert.equal(result.progId, progId);
      assert.equal(result.count, itemIds.length);
      assert.equal(result.chunkSize, 500);
      assert.equal(result.results.length, itemIds.length);
      assert.deepEqual(result.results.map((item) => item.itemId), itemIds);
      assert.equal(result.successCount >= 1, true);
      assert.equal(result.failureCount >= 1, true);
      assert.equal(result.results[result.results.length - 1].success, false);
    }
  },
  {
    name: "readBatch clamps chunkSize",
    fn: async () => {
      const high = await addon.readBatch(connection, { progId, itemIds: [item1], chunkSize: 5000 });
      assert.equal(high.chunkSize, 1000);
      const low = await addon.readBatch(connection, { progId, itemIds: [item1], chunkSize: 0 });
      assert.equal(low.chunkSize, 500);
    }
  }
];

if (config.asyncEnabled) {
  tests.push({
    name: "read async returns value metadata for item1",
    fn: async () => {
      const result = await addon.read(connection, { progId, itemId: item1, mode: "async" });
      assert.equal(result.success, true);
      assert.equal(result.mode, "async");
    }
  });
}

if (config.subscribeEnabled) {
  tests.push({
    name: "subscribe emits ready and closes",
    fn: async () => {
      const events = [];
      const handle = addon.subscribe(connection, {
        progId,
        itemIds: [item1],
        updateRateMs: 1000
      }, (event) => {
        events.push(event);
      });

      try {
        await withTimeout(new Promise((resolve, reject) => {
          const started = Date.now();
          const timer = setInterval(() => {
            const errorEvent = events.find((event) => event.type === "error");
            if (errorEvent) {
              clearInterval(timer);
              reject(new Error(errorEvent.message || errorEvent.error || "subscription error"));
              return;
            }
            if (events.some((event) => event.type === "ready")) {
              clearInterval(timer);
              resolve();
              return;
            }
            if (Date.now() - started > 15000) {
              clearInterval(timer);
              reject(new Error("subscription ready event was not received"));
            }
          }, 100);
        }), 20000, "subscription ready wait");
      } finally {
        handle.close();
      }
    }
  });
}

if (config.writeEnabled) {
  tests.push({
    name: "write opt-in safe item and read back",
    fn: async () => {
      assert.equal(!!config.writeItem, true, "OPCDA_TEST_WRITE_ITEM is required when OPCDA_TEST_WRITE=1");
      const value = parseWriteValue(config.writeType, config.writeValue);
      const writeResult = await addon.write(connection, {
        progId,
        itemId: config.writeItem,
        mode: "sync",
        type: config.writeType,
        value,
        allowWrite: true
      });
      assert.equal(writeResult.success, true);

      const readResult = await addon.read(connection, {
        progId,
        itemId: config.writeItem,
        mode: "sync"
      });
      assert.equal(readResult.success, true);
    }
  });
}

runTests(tests);
