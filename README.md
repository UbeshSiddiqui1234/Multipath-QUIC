# MP-QUIC with ML Packet Scheduler

A multipath QUIC file-transfer system that uses a Q-Learning ML model to
intelligently schedule packets across two network paths (Wi-Fi + Cellular),
controlled and monitored through a live React dashboard.

---

## Project Structure

```
mpquic-ml-project/
├── client.cpp                    ← MP-QUIC sender with ML scheduler (runs on h1)
├── server.cpp                    ← MP-QUIC receiver (runs on h2)
├── Makefile                      ← builds client and server
├── topology.py                   ← Mininet 2-path topology
├── test_file.dat                 ← 100 KB test file to transfer
├── q_table_trained.json          ← pre-trained Q-Learning model (500k steps)
├── dqn_model.pt                  ← pre-trained DQN model (PyTorch)
├── dashboard-backend/
│   ├── server.js                 ← Express backend (port 5000)
│   └── package.json
└── multipath-dashboard/
    └── multipath-dashboard/
        ├── src/App.js            ← React dashboard
        └── package.json
```

---

## Requirements

### System
- Ubuntu 20.04 / 22.04 (or Debian-based Linux)
- Python 3.8+
- Mininet 2.3+
- g++ with C++17 support

### Install system dependencies
```bash
sudo apt update
sudo apt install -y build-essential g++ mininet

# Node.js v18
curl -fsSL https://deb.nodesource.com/setup_18.x | sudo -E bash -
sudo apt install -y nodejs
```

---

## One-time Setup

### 1. Build the C++ binaries
```bash
cd mpquic-ml-project
make
```
Produces `./client` and `./server` in the project root.

### 2. Install Node backend dependencies
```bash
cd mpquic-ml-project/dashboard-backend
npm install
```

### 3. Install React dashboard dependencies
```bash
cd mpquic-ml-project/multipath-dashboard/multipath-dashboard
npm install
```

---

## Running the Project

> IMPORTANT: always start components in this exact order.
> Node must create control.txt before Mininet launches the C++ client.

### Terminal 1 — Node backend
```bash
cd mpquic-ml-project/dashboard-backend
node server.js
```
Expected:
```
[init] control.txt created/reset at .../control.txt
Dashboard backend on http://localhost:5000
```

### Terminal 2 — React dashboard
```bash
cd mpquic-ml-project/multipath-dashboard/multipath-dashboard
npm start
```
Opens http://localhost:3000 in your browser.

### Terminal 3 — Mininet topology
```bash
cd mpquic-ml-project
sudo python3 topology.py
```
Creates two hosts connected by two paths:
- Path A: 10.0.1.x  100 Mbps / 5 ms RTT  (Wi-Fi)
- Path B: 10.0.2.x   10 Mbps / 50 ms RTT (Cellular)

### In the Mininet CLI — start server and client
```
mininet> h2 ./server &
mininet> h1 ./client
```
The client prints:
```
[Transfer #1] Waiting for START from React Dashboard...
```

### In the browser — click START TRANSFER
Go to http://localhost:3000, choose a scheduler mode, and click START TRANSFER.

---

## Scheduler Modes

| Mode | Name        | Description |
|------|-------------|-------------|
| 0    | Heuristic   | Score formula: (BW/RTT) x (1-loss) x (1/queue) |
| 1    | Round-Robin | Alternates paths evenly |
| 2    | Lowest RTT  | Always picks path with lowest measured RTT |
| 3    | Q-Learning  | ML-trained adaptive scheduler (default) |

Override from CLI:
```bash
h1 ./client --mode 0
h1 ./client --mode 3
```

The Q-Learning model loads `q_table_trained.json` on startup and saves
an updated model after every transfer, improving over time.

---

## Dashboard Features

| Feature | Description |
|---------|-------------|
| Timeline tab | Live packet flow — SENT / ACK / TIMEOUT arrows per path |
| Reports tab | Per-transfer: time, throughput, delivery rate, avg RTT, path split |
| Stats bar | Live packet counters and transfer time |
| Scheduler selector | Switch mode before any transfer |
| Bandwidth sliders | Adjust Path A (1-150 Mbps) and Path B (1-50 Mbps) live |
| Completion banner | Transfer time shown immediately on completion |

Timeline data is preserved after each transfer and only cleared when
the next one starts.

---

## Architecture

```
React dashboard
      |  POST /api/control  { status, bwA, bwB, mode }
      v
Node backend  (port 5000)
      |  writes  control.txt  (owned by Node — never by root/Mininet)
      v
C++ client (h1)  polls control.txt every 500 ms
      |  reads status=start  -> begins transfer
      |
      |-- chooses path via ML scheduler
      |-- sends packet (Path A: 10.0.1.2:8080 or Path B: 10.0.2.2:8080)
      |-- receives ACK -> updates Q-table with RTT reward
      `-- logs event to metrics.csv

Node backend reads metrics.csv every 500 ms
      v
React dashboard renders live timeline
```

### Q-Learning reward
```
reward = -(RTT_ms + 10 * loss_penalty)
```
loss_penalty is 0 on successful ACK, 1.0 on timeout.

---

## Troubleshooting

### bind() failed on Path A / Path B
Server is running on the wrong node. Server must run on h2, client on h1:
```
mininet> h2 ./server &
mininet> h1 ./client
```

### Client stuck at "Waiting for START"
Check control.txt exists and contains the right value:
```bash
cat mpquic-ml-project/control.txt
# After clicking START it should show: status=start
```

### EACCES or EPERM on control.txt
Node was not started before Mininet. Fix:
```bash
sudo rm mpquic-ml-project/control.txt
# Restart Node first, then Mininet
```

### Dashboard shows no packets
Verify Node backend is running:
```bash
curl http://localhost:5000/api/metrics
```

---

## Network Topology

```
h1 (10.0.1.1 / 10.0.2.1)
   |
   |--- Path A (s1) --- 100 Mbps, 5 ms  ---> 10.0.1.2 (h2)
   `--- Path B (s2) ---  10 Mbps, 50 ms ---> 10.0.2.2 (h2)
```
