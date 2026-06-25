"use strict";

const path = require("path");

function loadNative() {
    const candidates = [
        path.join(__dirname, "..", "build", "Release", "opcda_recon.node"),
        path.join(__dirname, "..", "build", "Debug", "opcda_recon.node")
    ];
    const errors = [];
    for (const candidate of candidates) {
        try {
            return require(candidate);
        } catch (error) {
            errors.push(`${candidate}: ${error.message}`);
        }
    }
    const message = [
        "Could not load native OPC DA addon.",
        "Run `npm run build` in the node-red-contrib-opcda-recon package directory.",
        ...errors
    ].join("\n");
    throw new Error(message);
}

const native = loadNative();

function pick(value, fallback) {
    return value === undefined || value === null || value === "" ? fallback : value;
}

function asPositiveInteger(value, fallback) {
    const parsed = Number.parseInt(value, 10);
    return Number.isFinite(parsed) && parsed > 0 ? parsed : fallback;
}

function asPageNumber(value, fallback) {
    const parsed = Number.parseInt(value, 10);
    return Number.isFinite(parsed) && parsed >= 1 ? parsed : fallback;
}

function parseItemIds(value) {
    if (Array.isArray(value)) {
        return value.map((item) => String(item).trim()).filter(Boolean);
    }
    const text = String(value || "").trim();
    if (!text) {
        return [];
    }
    if (text.startsWith("[")) {
        try {
            const parsed = JSON.parse(text);
            if (Array.isArray(parsed)) {
                return parseItemIds(parsed);
            }
        } catch (error) {
            // Fall through to newline parsing so a partially typed editor value
            // is still treated as plain text instead of breaking the node.
        }
    }
    return text
        .split(/\r?\n/)
        .map((line) => line.trim())
        .filter(Boolean);
}

function applyResult(node, msg, send, done, promise) {
    node.status({ fill: "blue", shape: "dot", text: "running" });
    promise
        .then((payload) => {
            msg.payload = payload;
            node.status({ fill: "green", shape: "dot", text: "ok" });
            send(msg);
            if (done) {
                done();
            }
        })
        .catch((error) => {
            node.status({ fill: "red", shape: "ring", text: "error" });
            if (done) {
                done(error);
            } else {
                node.error(error, msg);
            }
        });
}

module.exports = function registerOpcDaNodes(RED) {
    const adminPermission = RED.auth && RED.auth.needsPermission
        ? RED.auth.needsPermission("opcda-browse-paged.read")
        : function allow(req, res, next) { next(); };

    function OpcDaConnectionNode(config) {
        RED.nodes.createNode(this, config);
        this.name = config.name;
        this.host = config.host;
        this.domain = config.domain || "";

        this.getConnection = function getConnection() {
            return {
                host: this.host,
                domain: this.domain || "",
                username: this.credentials ? (this.credentials.username || "") : "",
                password: this.credentials ? (this.credentials.password || "") : ""
            };
        };

        this.on("close", function close(done) {
            this.status({});
            done();
        });
    }

    RED.nodes.registerType("opcda-connection", OpcDaConnectionNode, {
        credentials: {
            username: { type: "text" },
            password: { type: "password" }
        }
    });

    function getConnectionNode(node, config) {
        const connection = RED.nodes.getNode(config.connection);
        if (!connection) {
            throw new Error("OPC DA connection is not configured");
        }
        return connection;
    }

    function OpcDaDiscoverNode(config) {
        RED.nodes.createNode(this, config);
        const node = this;
        node.name = config.name;
        node.connection = getConnectionNode(node, config);

        node.on("input", function onInput(msg, send, done) {
            send = send || function legacySend() { node.send.apply(node, arguments); };
            applyResult(node, msg, send, done, native.discover(node.connection.getConnection()));
        });
    }

    RED.nodes.registerType("opcda-discover", OpcDaDiscoverNode);

    function OpcDaStatusNode(config) {
        RED.nodes.createNode(this, config);
        const node = this;
        node.name = config.name;
        node.connection = getConnectionNode(node, config);
        node.progId = config.progId;

        node.on("input", function onInput(msg, send, done) {
            send = send || function legacySend() { node.send.apply(node, arguments); };
            const progId = pick(msg.progId, node.progId);
            if (!progId) {
                const error = new Error("progId is required");
                if (done) done(error); else node.error(error, msg);
                return;
            }
            applyResult(node, msg, send, done, native.status(node.connection.getConnection(), progId));
        });
    }

    RED.nodes.registerType("opcda-status", OpcDaStatusNode);

    function OpcDaBrowseNode(config) {
        RED.nodes.createNode(this, config);
        const node = this;
        node.name = config.name;
        node.connection = getConnectionNode(node, config);
        node.progId = config.progId;
        node.limit = asPositiveInteger(config.limit, 100);

        node.on("input", function onInput(msg, send, done) {
            send = send || function legacySend() { node.send.apply(node, arguments); };
            const payload = msg.payload || {};
            const progId = pick(pick(msg.progId, payload.progId), node.progId);
            if (!progId) {
                const error = new Error("progId is required");
                if (done) done(error); else node.error(error, msg);
                return;
            }
            applyResult(node, msg, send, done, native.browse(node.connection.getConnection(), {
                progId,
                limit: asPositiveInteger(pick(msg.limit, payload.limit), node.limit)
            }));
        });
    }

    RED.nodes.registerType("opcda-browse", OpcDaBrowseNode);

    if (RED.httpAdmin && RED.httpAdmin.post) {
        RED.httpAdmin.post("/opcda-recon/browse-page", adminPermission, function browsePageAdmin(req, res) {
            const body = req.body || {};
            const connectionId = body.connectionId;
            const connection = RED.nodes.getNode(connectionId);
            if (!connection || typeof connection.getConnection !== "function") {
                res.status(404).json({
                    error: "OPC DA connection is not deployed. Deploy/save the connection first, then reopen the picker."
                });
                return;
            }
            const progId = String(body.progId || "").trim();
            if (!progId) {
                res.status(400).json({ error: "progId is required" });
                return;
            }

            native.browsePage(connection.getConnection(), {
                progId,
                page: asPageNumber(body.page, 1),
                pageSize: asPositiveInteger(body.pageSize, 100),
                filter: String(body.filter || ""),
                refresh: body.refresh === true || body.refresh === "true"
            }).then((result) => {
                res.json(result);
            }).catch((error) => {
                res.status(500).json({ error: error.message || String(error) });
            });
        });
    }

    function OpcDaBrowsePagedNode(config) {
        RED.nodes.createNode(this, config);
        const node = this;
        node.name = config.name;
        node.connection = getConnectionNode(node, config);
        node.progId = config.progId;
        node.itemIds = parseItemIds(config.itemIds);
        if (node.itemIds.length === 0 && config.itemId) {
            node.itemIds = parseItemIds(config.itemId);
        }
        node.itemId = node.itemIds[0] || "";

        node.status(node.itemIds.length
            ? { fill: "green", shape: "dot", text: `selected ${node.itemIds.length}` }
            : { fill: "grey", shape: "ring", text: "no selection" });

        node.on("input", function onInput(msg, send, done) {
            send = send || function legacySend() { node.send.apply(node, arguments); };
            if (!node.progId) {
                const error = new Error("progId is required");
                if (done) done(error); else node.error(error, msg);
                return;
            }
            if (node.itemIds.length === 0) {
                const error = new Error("No OPC items selected");
                node.status({ fill: "yellow", shape: "ring", text: "no selection" });
                if (done) done(error); else node.error(error, msg);
                return;
            }
            const itemIds = node.itemIds.slice();
            msg.progId = node.progId;
            msg.itemIds = itemIds;
            msg.itemId = itemIds[0] || "";
            msg.payload = {
                progId: node.progId,
                itemIds,
                itemId: itemIds[0] || ""
            };
            node.status({ fill: "green", shape: "dot", text: `selected ${itemIds.length}` });
            send(msg);
            if (done) {
                done();
            }
        });
    }

    RED.nodes.registerType("opcda-browse-paged", OpcDaBrowsePagedNode);

    function OpcDaReadNode(config) {
        RED.nodes.createNode(this, config);
        const node = this;
        node.name = config.name;
        node.connection = getConnectionNode(node, config);
        node.progId = config.progId;
        node.itemId = config.itemId;
        node.mode = config.mode || "sync";

        node.on("input", function onInput(msg, send, done) {
            send = send || function legacySend() { node.send.apply(node, arguments); };
            const payload = msg.payload || {};
            const progId = pick(pick(msg.progId, payload.progId), node.progId);
            const itemId = pick(pick(msg.itemId, payload.itemId), node.itemId);
            const mode = pick(pick(msg.mode, payload.mode), node.mode);
            if (!progId || !itemId) {
                const error = new Error("progId and itemId are required");
                if (done) done(error); else node.error(error, msg);
                return;
            }
            applyResult(node, msg, send, done, native.read(node.connection.getConnection(), {
                progId,
                itemId,
                mode
            }));
        });
    }

    RED.nodes.registerType("opcda-read", OpcDaReadNode);

    function OpcDaReadBatchNode(config) {
        RED.nodes.createNode(this, config);
        const node = this;
        node.name = config.name;
        node.connection = getConnectionNode(node, config);
        node.progId = config.progId;
        node.itemIds = parseItemIds(config.itemIds);
        node.chunkSize = asPositiveInteger(config.chunkSize, 500);

        node.on("input", function onInput(msg, send, done) {
            send = send || function legacySend() { node.send.apply(node, arguments); };
            const payload = msg.payload || {};
            const progId = pick(pick(msg.progId, payload.progId), node.progId);
            const itemIds = parseItemIds(pick(pick(msg.itemIds, payload.itemIds), node.itemIds));
            const chunkSize = asPositiveInteger(
                pick(pick(msg.chunkSize, payload.chunkSize), node.chunkSize),
                500
            );
            if (!progId || itemIds.length === 0) {
                const error = new Error("progId and itemIds are required");
                if (done) done(error); else node.error(error, msg);
                return;
            }
            applyResult(node, msg, send, done, native.readBatch(node.connection.getConnection(), {
                progId,
                itemIds,
                chunkSize
            }));
        });
    }

    RED.nodes.registerType("opcda-read-batch", OpcDaReadBatchNode);

    function OpcDaSubscribeNode(config) {
        RED.nodes.createNode(this, config);
        const node = this;
        node.name = config.name;
        node.connection = getConnectionNode(node, config);
        node.progId = config.progId;
        node.itemIds = parseItemIds(config.itemIds);
        node.updateRateMs = asPositiveInteger(config.updateRateMs, 1000);
        node.subscription = null;

        function stopSubscription() {
            if (node.subscription) {
                node.subscription.close();
                node.subscription = null;
            }
        }

        function startSubscription() {
            if (!node.progId || node.itemIds.length === 0) {
                const error = new Error("progId and itemIds are required");
                node.status({ fill: "red", shape: "ring", text: "not configured" });
                node.error(error);
                return;
            }

            node.status({ fill: "blue", shape: "dot", text: "connecting" });
            try {
                node.subscription = native.subscribe(node.connection.getConnection(), {
                    progId: node.progId,
                    itemIds: node.itemIds,
                    updateRateMs: node.updateRateMs
                }, function onSubscriptionEvent(event) {
                    if (!event || !event.type) {
                        return;
                    }
                    if (event.type === "ready") {
                        node.status({
                            fill: "green",
                            shape: "dot",
                            text: `subscribed ${event.itemCount || node.itemIds.length}`
                        });
                        return;
                    }
                    if (event.type === "closed") {
                        node.status({});
                        return;
                    }
                    if (event.type === "error" || event.type === "shutdown") {
                        const message = event.message || event.error || "OPC DA subscription error";
                        node.status({ fill: "red", shape: "ring", text: event.type });
                        node.error(new Error(message));
                        return;
                    }
                    if (event.type === "data") {
                        node.send({
                            topic: event.itemId,
                            payload: event.value,
                            opcda: {
                                host: event.host,
                                progId: event.progId,
                                itemId: event.itemId,
                                value: event.value,
                                variantType: event.variantType,
                                quality: event.quality,
                                qualityRaw: event.qualityRaw,
                                timestamp: event.timestamp,
                                error: event.error,
                                success: event.success,
                                revisedUpdateRateMs: event.revisedUpdateRateMs
                            }
                        });
                    }
                });
            } catch (error) {
                node.subscription = null;
                node.status({ fill: "red", shape: "ring", text: "error" });
                node.error(error);
            }
        }

        startSubscription();

        node.on("close", function close(removed, done) {
            if (typeof removed === "function") {
                done = removed;
            }
            try {
                stopSubscription();
                node.status({});
                if (done) done();
            } catch (error) {
                if (done) done(error); else node.error(error);
            }
        });
    }

    RED.nodes.registerType("opcda-subscribe", OpcDaSubscribeNode);

    function OpcDaWriteNode(config) {
        RED.nodes.createNode(this, config);
        const node = this;
        node.name = config.name;
        node.connection = getConnectionNode(node, config);
        node.progId = config.progId;
        node.itemId = config.itemId;
        node.mode = config.mode || "sync";
        node.type = config.type || "string";
        node.value = config.value;
        node.enableWrites = config.enableWrites === true || config.enableWrites === "true";

        node.on("input", function onInput(msg, send, done) {
            send = send || function legacySend() { node.send.apply(node, arguments); };

            if (!node.enableWrites || msg.allowWrite !== true) {
                const error = new Error("OPC DA write rejected: enableWrites must be checked and msg.allowWrite must be true");
                node.status({ fill: "yellow", shape: "ring", text: "write blocked" });
                if (done) done(error); else node.error(error, msg);
                return;
            }

            const progId = pick(msg.progId, node.progId);
            const itemId = pick(msg.itemId, node.itemId);
            const mode = pick(msg.mode, node.mode);
            const type = pick(msg.type, node.type);
            const value = msg.payload !== undefined ? msg.payload : node.value;
            if (!progId || !itemId || !type) {
                const error = new Error("progId, itemId, and type are required");
                if (done) done(error); else node.error(error, msg);
                return;
            }

            applyResult(node, msg, send, done, native.write(node.connection.getConnection(), {
                progId,
                itemId,
                mode,
                type,
                value,
                allowWrite: true
            }));
        });
    }

    RED.nodes.registerType("opcda-write", OpcDaWriteNode);
};
