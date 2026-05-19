const express = require('express');
const mongoose = require('mongoose');
const cors = require('cors');
const http = require('http');
const { Server } = require('socket.io');
require('dotenv').config();

const app = express();
const server = http.createServer(app);
const io = new Server(server, { cors: { origin: '*' } });

app.use(cors());
app.use(express.json());

// Expose io to routes if needed
app.use((req, res, next) => {
    req.io = io;
    next();
});

let currentAction = {
    action: "IDLE",
    targetTagId: ""
};

let pendingScans = [];

// Device Command Polling Endpoint
app.get('/api/device/command', (req, res) => {
    res.json(currentAction);
});

// Update Device Action Endpoint
app.post('/api/device/action', (req, res) => {

    console.log("=================================");
    console.log("DEVICE ACTION REQUEST RECEIVED");
    console.log("BODY:", req.body);
    console.log("=================================");

    try {

        currentAction = {
            action: req.body.action || "IDLE",
            targetTagId: req.body.targetTagId || ""
        };

        console.log("UPDATED currentAction:");
        console.log(currentAction);

        return res.status(200).json({
            success: true,
            action: currentAction
        });

    } catch (err) {

        console.error("DEVICE ACTION ERROR:");
        console.error(err);

        return res.status(500).json({
            success: false,
            error: err.message
        });
    }
});

// Trigger Scan from Frontend
app.post('/api/trigger-scan', (req, res) => {
    currentAction.action = "ADD_ASSET";
    pendingScans = [];
    res.json({ success: true, message: "Scan triggered" });
});

// Get Pending Scans (if using the add-asset.html approach)
app.get('/api/pending-scans', (req, res) => {
    res.json(pendingScans);
});

// Store Assets manually from Frontend
app.post('/api/assets', async (req, res) => {
    const { epc, name } = req.body;
    // We can simulate saving it or call itemController logic
    // For now we will just use the items API logic directly
    // Let's redirect to /api/items or handle it here
    req.body = { tagId: epc, itemName: name, rssi: -50 };
    require('./controllers/itemController').createOrUpdateItem(req, res);
});

// ESP32 posts live RSSI updates for Find Asset here
app.post('/api/items/location', (req, res) => {
    const { tagId, rssi } = req.body;
    io.emit('live_rssi', { tagId, rssi });
    res.json({ success: true });
});

global.isMongoConnected = false;

if (process.env.MONGO_URI) {
    try {
        mongoose.connect(process.env.MONGO_URI)
            .then(() => {
                console.log('MongoDB Connected successfully!');
                global.isMongoConnected = true;
            })
            .catch(err => {
                console.log('MongoDB connection failed. Falling back to local JSON database.', err.message);
                global.isMongoConnected = false;
            });
    } catch (err) {
        console.log('MongoDB synchronous setup failed. Falling back to local JSON database.', err.message);
        global.isMongoConnected = false;
    }
} else {
    console.log('No MONGO_URI provided. Running on Fail-Safe Local JSON Database!');
    global.isMongoConnected = false;
}

const path = require('path');

// Middleware to intercept ESP32 scans for ADD_ASSET
app.use('/api/items', (req, res, next) => {
    if (req.method === 'POST' && req.body && req.body.tagId && currentAction.action === 'ADD_ASSET' && req.path === '/') {
        // Reset action to IDLE to ensure only ONE scan happens
        currentAction.action = 'IDLE';
        currentAction.targetTagId = '';
        console.log("ESP32 scanned a tag. Resetting backend state to IDLE and emitting tag_scanned.");
        io.emit('tag_scanned', { tagId: req.body.tagId });
        return res.status(200).json({ success: true, message: "Tag scanned, pending user save" });
    }
    next();
}, require('./routes/itemRoutes'));

// Serve Static Frontend files in production
app.use(express.static(path.join(__dirname, '../frontend')));

// Serve the index.html for any frontend React routes
app.use((req, res) => {
    res.sendFile(path.join(__dirname, '../frontend/index.html'));
});

// Socket.io connection handling
io.on('connection', (socket) => {
    console.log('Frontend connected via WebSocket');
});

const PORT = process.env.PORT || 5000;
server.listen(PORT, () => {
    console.log(`Server Running on Port ${PORT}`);
});

module.exports = { app, server, currentAction, pendingScans };