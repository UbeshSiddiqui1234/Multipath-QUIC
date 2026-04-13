/*
 * MP-QUIC Client with ML Packet Scheduler
 * =========================================
 * Merges the original mpquic dashboard-driven client with the Q-Learning
 * packet scheduler from nnd/ml.
 *
 * Scheduling modes (set via control.txt or command-line --mode):
 *   0  Heuristic    — original score-based scheduler (BW/RTT/loss/queue)
 *   1  Round-Robin  — baseline: alternates paths evenly
 *   2  Lowest RTT   — greedy: always picks the path with lowest RTT
 *   3  Q-Learning   — online tabular Q-Learning (default)
 *
 * Pre-trained Q-table is loaded from q_table_trained.json on startup.
 * The model continues to learn online during every transfer.
 *
 * Dashboard integration (control.txt):
 *   status=start|wait
 *   bwA=<Mbps>
 *   bwB=<Mbps>
 *   mode=<0|1|2|3>          ← NEW: hot-swap scheduler
 *
 * Compile:
 *   g++ -std=c++17 -O2 -pthread -o client client.cpp
 *
 * Run on h1 (Mininet):
 *   ./client                 # waits for dashboard START
 *   ./client --mode 3        # force Q-Learning, still waits for dashboard
 */

#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>
#include <map>
#include <set>
#include <thread>
#include <mutex>
#include <atomic>
#include <random>
#include <chrono>
#include <cstring>
#include <string>
#include <algorithm>
#include <cassert>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>

using namespace std;
using namespace chrono;

// ════════════════════════════════════════════════════════════════════════════
//  WIRE PROTOCOL  (must match server.cpp exactly)
// ════════════════════════════════════════════════════════════════════════════

#pragma pack(push, 1)
struct QuicHeader {
    uint32_t connection_id;
    uint32_t sequence_number;
    uint8_t  path_id;
    uint16_t payload_size;
    bool     is_last_packet;
};

struct AckHeader {
    uint32_t acknowledged_sequence;
};
#pragma pack(pop)

static constexpr int    PACKET_SIZE    = 1024;
static constexpr int    MAX_RETRIES    = 5;
static constexpr int    ACK_TIMEOUT_MS = 500;
static constexpr uint32_t CONN_ID      = 0xDEADBEEF;

// ════════════════════════════════════════════════════════════════════════════
//  PER-PATH RUNTIME STATE
// ════════════════════════════════════════════════════════════════════════════

struct PathState {
    int    path_id    = 0;
    float  rtt_ms     = 20.0f;
    float  bandwidth  = 100.0f;   // Mbps — updated from control.txt
    float  loss_rate  = 0.01f;
    int    queue_len  = 0;

    void update_rtt(float sample_ms) {
        const float alpha = 0.125f;
        rtt_ms = (1.0f - alpha) * rtt_ms + alpha * sample_ms;
        queue_len = max(0, queue_len - 1);
    }
};

// ════════════════════════════════════════════════════════════════════════════
//  PACKET RECORD  (unacked window)
// ════════════════════════════════════════════════════════════════════════════

struct PacketRecord {
    vector<char>             payload;
    steady_clock::time_point send_time;
    int                      socket_fd;
    sockaddr_in              dest_addr;
    int                      path_id;
    int                      retries = 0;
};

// ════════════════════════════════════════════════════════════════════════════
//  GLOBAL STATE
// ════════════════════════════════════════════════════════════════════════════

static map<uint32_t, PacketRecord> unacked_packets;
static mutex                       ack_mutex;
static bool                        file_sent = false;

// CSV logger
static ofstream csv_file;
static mutex    csv_mutex;

// Dashboard control
static string system_status = "wait";
static int    sched_mode    = 3;       // default: Q-Learning

// Live path states (two paths: A=0, B=1)
static PathState path_states[2] = { {0, 20.0f, 100.0f, 0.01f, 0},
                                     {1, 50.0f,  10.0f, 0.05f, 0} };

// ════════════════════════════════════════════════════════════════════════════
//  Q-LEARNING SCHEDULER
// ════════════════════════════════════════════════════════════════════════════

/*
 * Tabular Q-Learning with the same discretisation used by train_scheduler.py
 * (nnd project) so that the pre-trained q_table_trained.json loads correctly.
 *
 * State  : (rtt_bin_A, bw_bin_A, loss_bin_A, queue_bin_A,
 *           rtt_bin_B, bw_bin_B, loss_bin_B, queue_bin_B)
 * Actions: 0 = Path A,  1 = Path B
 * Reward : -(rtt_ms + 10 * loss_penalty)
 * Update : Q(s,a) += α * (r - Q(s,a))          [simplified Bellman]
 */
struct QLearner {
    // ── Bin boundaries (must mirror Python QLearningScheduler bins) ──────
    static constexpr float RTT_B[]  = {10.f, 30.f, 60.f, 100.f, 150.f, 200.f};
    static constexpr float BW_B[]   = { 1.f, 10.f, 50.f, 100.f, 500.f};
    static constexpr float LOSS_B[] = {0.005f, 0.01f, 0.03f, 0.08f, 0.15f};
    static constexpr float Q_B[]    = { 3.f, 10.f, 25.f, 50.f, 100.f};

    int   num_paths;
    float alpha, gamma, epsilon, eps_end, eps_decay;

    map<vector<int>, vector<float>> Q;
    mt19937 rng;

    vector<int>  last_state;
    int          last_action = 0;
    size_t       total_steps = 0;
    size_t       q_updates   = 0;

    QLearner(int np = 2)
        : num_paths(np),
          alpha(0.1f), gamma(0.9f),
          epsilon(0.3f),          // start moderate; decays toward eps_end
          eps_end(0.02f), eps_decay(0.995f),
          rng(42) {}

    // ── Discretise a single float ─────────────────────────────────────────
    template<size_t N>
    static int bin(float v, const float (&b)[N]) {
        for (size_t i = 0; i < N; ++i) if (v < b[i]) return (int)i;
        return (int)N;
    }

    // ── Build state vector from current path metrics ──────────────────────
    vector<int> state(const PathState ps[], int np) const {
        vector<int> s;
        for (int i = 0; i < np; ++i) {
            s.push_back(bin(ps[i].rtt_ms,    RTT_B));
            s.push_back(bin(ps[i].bandwidth, BW_B));
            s.push_back(bin(ps[i].loss_rate, LOSS_B));
            s.push_back(bin((float)ps[i].queue_len, Q_B));
        }
        return s;
    }

    // ── Lazy Q-table lookup ───────────────────────────────────────────────
    vector<float>& q(const vector<int>& s) {
        auto it = Q.find(s);
        if (it == Q.end()) {
            Q[s] = vector<float>(num_paths, 0.0f);
            return Q[s];
        }
        return it->second;
    }

    // ── ε-greedy path selection ───────────────────────────────────────────
    int select(const PathState ps[], int np) {
        auto s = state(ps, np);
        ++total_steps;

        int pid;
        uniform_real_distribution<float> U(0.0f, 1.0f);
        if (U(rng) < epsilon) {
            uniform_int_distribution<int> R(0, num_paths - 1);
            pid = R(rng);                       // explore
        } else {
            auto& qv = q(s);
            pid = (int)(max_element(qv.begin(), qv.end()) - qv.begin()); // exploit
        }

        epsilon    = max(eps_end, epsilon * eps_decay);
        last_state  = s;
        last_action = pid;
        return pid;
    }

    // ── Q-table update after ACK ──────────────────────────────────────────
    void on_ack(int path_id, float rtt_ms, bool success) {
        if (last_state.empty()) return;
        float reward = -(rtt_ms + 10.0f * (success ? 0.0f : 1.0f));
        auto& qv = q(last_state);
        qv[path_id] += alpha * (reward - qv[path_id]);
        ++q_updates;
    }

    // ── Persistence ───────────────────────────────────────────────────────

    /*
     * Load a JSON Q-table produced by Python QLearningScheduler.save_model().
     * Format: {"q_table": {"(b0,b1,...)" : [q0, q1]}, "epsilon": 0.02, "steps": N}
     *
     * We parse the tuple key manually (no JSON library dependency).
     */
    bool load(const string& path) {
        ifstream f(path);
        if (!f.is_open()) return false;

        // Slurp the whole file
        ostringstream oss;
        oss << f.rdbuf();
        string raw = oss.str();

        // Extract epsilon
        auto ep = raw.find("\"epsilon\":");
        if (ep != string::npos) {
            epsilon = stof(raw.substr(ep + 10));
            epsilon = max(eps_end, epsilon);
        }

        // Parse every "key": [v0, v1] pair inside "q_table"
        size_t qt_start = raw.find("\"q_table\":");
        if (qt_start == string::npos) return false;

        size_t pos = qt_start;
        while (true) {
            // Find next quoted tuple key like "(0, 4, 2, 0, ...)"
            size_t ks = raw.find("\"(", pos);
            if (ks == string::npos) break;
            size_t ke = raw.find("\"", ks + 1);
            if (ke == string::npos) break;

            string key_str = raw.substr(ks + 1, ke - ks - 1);  // "(0,4,...)"

            // Parse key tuple
            vector<int> key;
            for (size_t i = 0; i < key_str.size(); ++i) {
                if (isdigit(key_str[i]) || key_str[i] == '-') {
                    key.push_back(stoi(key_str.substr(i)));
                    while (i < key_str.size() && (isdigit(key_str[i]) || key_str[i] == '-')) ++i;
                }
            }

            // Parse value array [q0, q1, ...]
            size_t va = raw.find('[', ke);
            size_t vz = raw.find(']', va);
            if (va == string::npos || vz == string::npos) break;
            string val_str = raw.substr(va + 1, vz - va - 1);

            vector<float> vals;
            istringstream vss(val_str);
            string tok;
            while (getline(vss, tok, ',')) {
                try { vals.push_back(stof(tok)); } catch (...) {}
            }

            if (!key.empty() && !vals.empty()) {
                // Resize if trained with different num_paths
                if ((int)vals.size() != num_paths)
                    vals.resize(num_paths, 0.0f);
                Q[key] = vals;
            }
            pos = vz + 1;
        }

        cout << "[QL] Loaded " << Q.size() << " Q-table entries from " << path
             << "  (ε=" << epsilon << ")\n";
        return true;
    }

    void save(const string& path) const {
        ofstream f(path);
        if (!f.is_open()) return;
        f << "{\"q_table\": {";
        bool first = true;
        for (auto& [k, v] : Q) {
            if (!first) f << ", ";
            first = false;
            f << "\"(";
            for (size_t i = 0; i < k.size(); ++i) {
                if (i) f << ", ";
                f << k[i];
            }
            f << ")\": [";
            for (size_t i = 0; i < v.size(); ++i) {
                if (i) f << ", ";
                f << v[i];
            }
            f << "]";
        }
        f << "}, \"epsilon\": " << epsilon
          << ", \"steps\": " << total_steps << "}";
        cout << "[QL] Saved Q-table (" << Q.size() << " states) to " << path << "\n";
    }
};

// ════════════════════════════════════════════════════════════════════════════
//  GLOBAL SCHEDULER INSTANCE
// ════════════════════════════════════════════════════════════════════════════

static QLearner g_ql(2);

// ════════════════════════════════════════════════════════════════════════════
//  CONTROL STATE READER  — reads control.txt written by Node backend
//
//  The file is created and owned by Node (normal user).
//  The C++ client only ever READS it — never writes or creates it.
//  This avoids all permission issues: Node owns the file, root/Mininet
//  only reads it.
//
//  Node backend writes on every POST /api/control:
//    status=wait   (or start)
//    bwA=100
//    bwB=10
//    mode=3
// ════════════════════════════════════════════════════════════════════════════

void update_from_control_file() {
    ifstream file("control.txt");
    if (!file.is_open()) return;

    string line;
    while (getline(file, line)) {
        // Strip \r (CRLF from Node on some systems) and trailing spaces
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();

        if      (line.find("status=") == 0) system_status            = line.substr(7);
        else if (line.find("bwA=")    == 0) path_states[0].bandwidth = stof(line.substr(4));
        else if (line.find("bwB=")    == 0) path_states[1].bandwidth = stof(line.substr(4));
        else if (line.find("mode=")   == 0) sched_mode               = stoi(line.substr(5));
    }
}

// ════════════════════════════════════════════════════════════════════════════
//  SCHEDULER DISPATCHER
//  mode 0 = Heuristic | 1 = Round-Robin | 2 = Lowest RTT | 3 = Q-Learning
// ════════════════════════════════════════════════════════════════════════════

static int rr_cursor = 0;

int choose_path() {
    switch (sched_mode) {
    case 0: {   // ── Heuristic (original formula) ─────────────────────────
        double sA = (path_states[0].bandwidth / path_states[0].rtt_ms)
                    * (1.0 - path_states[0].loss_rate)
                    * (1.0 / (1 + path_states[0].queue_len));
        double sB = (path_states[1].bandwidth / path_states[1].rtt_ms)
                    * (1.0 - path_states[1].loss_rate)
                    * (1.0 / (1 + path_states[1].queue_len));
        return (sA >= sB) ? 0 : 1;
    }
    case 1:     // ── Round-Robin ───────────────────────────────────────────
        return (rr_cursor++) % 2;

    case 2:     // ── Lowest RTT ────────────────────────────────────────────
        return (path_states[0].rtt_ms <= path_states[1].rtt_ms) ? 0 : 1;

    case 3:     // ── Q-Learning (default) ─────────────────────────────────
    default:
        return g_ql.select(path_states, 2);
    }
}

// ════════════════════════════════════════════════════════════════════════════
//  SOCKET HELPER
// ════════════════════════════════════════════════════════════════════════════

int create_socket(const char* local_ip) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in la{};
    la.sin_family = AF_INET;
    la.sin_port   = 0;
    inet_pton(AF_INET, local_ip, &la.sin_addr);
    bind(fd, (sockaddr*)&la, sizeof(la));
    return fd;
}

// ════════════════════════════════════════════════════════════════════════════
//  ACK LISTENER  (one thread per path)
// ════════════════════════════════════════════════════════════════════════════

void listen_for_acks(int sockfd, int path_idx, const string& path_name) {
    char buf[sizeof(AckHeader) + 16];

    // Set a 50 ms receive timeout so the thread wakes up regularly to check
    // file_sent even when no ACKs are arriving, instead of spinning with
    // MSG_DONTWAIT which burns CPU and starves other threads.
    struct timeval tv{ .tv_sec = 0, .tv_usec = 50'000 };
    setsockopt(sockfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    while (!file_sent) {
        sockaddr_in from{};
        socklen_t   flen = sizeof(from);
        // Blocking recv with 50 ms timeout — returns -1 on timeout, which is fine
        int n = recvfrom(sockfd, buf, sizeof(buf), 0,
                         (sockaddr*)&from, &flen);
        if (n < (int)sizeof(AckHeader)) continue;   // timeout or short read

        AckHeader ack;
        memcpy(&ack, buf, sizeof(AckHeader));

        lock_guard<mutex> lg(ack_mutex);
        auto it = unacked_packets.find(ack.acknowledged_sequence);
        if (it == unacked_packets.end()) continue;

        // RTT sample
        float rtt_ms = duration<float, milli>(
            steady_clock::now() - it->second.send_time).count();

        // Feed back into path state and Q-learner
        path_states[path_idx].update_rtt(rtt_ms);
        if (sched_mode == 3)
            g_ql.on_ack(path_idx, rtt_ms, /*success=*/true);

        unacked_packets.erase(it);

        // CSV log
        {
            lock_guard<mutex> lc(csv_mutex);
            if (csv_file.is_open()) {
                csv_file
                    << duration_cast<milliseconds>(
                           steady_clock::now().time_since_epoch()).count()
                    << ",ACK," << ack.acknowledged_sequence
                    << "," << path_name
                    << "," << rtt_ms << "\n";
                csv_file.flush();
            }
        }

        cout << "[" << path_name << "] ACK seq=" << ack.acknowledged_sequence
             << "  RTT=" << rtt_ms << "ms"
             << "  ε=" << g_ql.epsilon << "\n";
    }
}

// ════════════════════════════════════════════════════════════════════════════
//  RETRANSMISSION DAEMON
// ════════════════════════════════════════════════════════════════════════════

void retransmission_daemon(int sock_a, int sock_b,
                            sockaddr_in dest_a, sockaddr_in dest_b) {
    while (!file_sent || !unacked_packets.empty()) {
        this_thread::sleep_for(milliseconds(50));  // sleep FIRST, outside lock

        auto now = steady_clock::now();

        // Collect timed-out packets under lock, then send outside lock
        // so ACK threads are never blocked for the full sweep duration.
        vector<pair<uint32_t, PacketRecord>> to_retx;
        vector<uint32_t>                     to_drop;

        {
            lock_guard<mutex> lg(ack_mutex);
            for (auto it = unacked_packets.begin(); it != unacked_packets.end(); ++it) {
                auto& [seq, rec] = *it;
                auto elapsed = duration_cast<milliseconds>(now - rec.send_time).count();
                if (elapsed > ACK_TIMEOUT_MS) {
                    if (rec.retries >= MAX_RETRIES) {
                        to_drop.push_back(seq);
                    } else {
                        to_retx.push_back({seq, rec});
                        rec.send_time = now;   // reset timer under lock
                        rec.retries++;
                    }
                }
            }
            for (uint32_t seq : to_drop) {
                if (sched_mode == 3)
                    g_ql.on_ack(unacked_packets[seq].path_id,
                                ACK_TIMEOUT_MS, /*success=*/false);
                unacked_packets.erase(seq);
                cerr << "FATAL: pkt " << seq << " max retries — dropped\n";
            }
        }
        // Lock released — now send retransmissions without blocking ACK threads
        for (auto& [seq, rec] : to_retx) {
            int new_path = choose_path();
            int         tfd   = (new_path == 0) ? sock_a : sock_b;
            sockaddr_in tdest = (new_path == 0) ? dest_a : dest_b;
            path_states[new_path].queue_len++;

            sendto(tfd, rec.payload.data(), rec.payload.size(), 0,
                   (sockaddr*)&tdest, sizeof(tdest));

            {
                lock_guard<mutex> lc(csv_mutex);
                if (csv_file.is_open()) {
                    csv_file
                        << duration_cast<milliseconds>(now.time_since_epoch()).count()
                        << ",TIMEOUT," << seq
                        << "," << (new_path == 0 ? "Path A" : "Path B")
                        << ",0\n";
                    csv_file.flush();
                }
            }
            cout << "!!! RETX pkt=" << seq
                 << " → Path " << (new_path == 0 ? "A" : "B")
                 << " (retry " << rec.retries << ")\n";
        }
    }
}

// ════════════════════════════════════════════════════════════════════════════
//  MAIN
// ════════════════════════════════════════════════════════════════════════════

int main(int argc, char* argv[]) {
    // ── Parse --mode N flag ──────────────────────────────────────────────
    for (int i = 1; i < argc - 1; ++i) {
        if (string(argv[i]) == "--mode")
            sched_mode = atoi(argv[i + 1]);
    }

    static const char* MODE_NAMES[] = {
        "Heuristic", "Round-Robin", "Lowest-RTT", "Q-Learning"
    };

    cout << "╔══════════════════════════════════════════════════════╗\n";
    cout << "║      MP-QUIC Client  ·  ML Packet Scheduler          ║\n";
    cout << "╚══════════════════════════════════════════════════════╝\n";
    cout << "  Scheduler : " << MODE_NAMES[min(sched_mode, 3)] << "\n\n";

    // ── Load pre-trained Q-table ─────────────────────────────────────────
    if (sched_mode == 3) {
        if (!g_ql.load("q_table_trained.json"))
            cout << "[QL] No pre-trained model found — starting fresh.\n";
    }

    // ── Create sockets ───────────────────────────────────────────────────
    int sock_a = create_socket("10.0.1.1");
    int sock_b = create_socket("10.0.2.1");

    sockaddr_in dest_a{}, dest_b{};
    dest_a.sin_family = AF_INET; dest_a.sin_port = htons(8080);
    dest_b.sin_family = AF_INET; dest_b.sin_port = htons(8080);
    inet_pton(AF_INET, "10.0.1.2", &dest_a.sin_addr);
    inet_pton(AF_INET, "10.0.2.2", &dest_b.sin_addr);

    // ════════════════════════════════════════════════════════════════════
    //  INFINITE DAEMON LOOP  — handles one transfer per iteration
    // ════════════════════════════════════════════════════════════════════
    int transfer_count = 0;

    while (true) {
        ++transfer_count;

        // 1. Reset local per-transfer state only.
        //    Do NOT call update_from_control_file() here — if the dashboard
        //    already sent status=start before we looped back, reading it now
        //    then immediately overwriting with "wait" would lose that signal.
        //    The wait loop below does its own polling and will catch it.
        system_status = "wait";
        file_sent     = false;
        rr_cursor     = 0;
        path_states[0].queue_len = 0;
        path_states[1].queue_len = 0;
        unacked_packets.clear();

        // 2. Reset CSV
        {
            lock_guard<mutex> lc(csv_mutex);
            csv_file.open("metrics.csv", ios::trunc);
            csv_file << "Timestamp,EventType,SequenceNumber,Path,RTT_ms\n";
            csv_file.flush();
        }

        // 3. Wait for dashboard START
        cout << "\n[Transfer #" << transfer_count
             << "] Waiting for START from React Dashboard…\n";
        int poll_count = 0;
        while (system_status != "start") {
            update_from_control_file();
            if (++poll_count % 10 == 0)   // print every 5 seconds
                cout << "  [poll] status='" << system_status << "'  (polling backend)\n";
            usleep(500'000);
        }
        cout << "START received!  Mode=" << MODE_NAMES[min(sched_mode, 3)] << "\n";

        // 4. Launch threads
        thread ack_a(listen_for_acks, sock_a, 0, "Path A");
        thread ack_b(listen_for_acks, sock_b, 1, "Path B");
        thread retx(retransmission_daemon, sock_a, sock_b, dest_a, dest_b);

        // 5. Open file
        ifstream data_file("test_file.dat", ios::binary);
        if (!data_file) {
            cerr << "ERROR: test_file.dat not found.\n";
            return 1;
        }

        // 6. Send loop
        auto t_start = steady_clock::now();
        uint32_t seq_num = 1;
        char fbuf[PACKET_SIZE];

        while (true) {
            data_file.read(fbuf, PACKET_SIZE);
            int bytes = (int)data_file.gcount();
            if (bytes == 0) break;

            // Build packet
            QuicHeader hdr{};
            hdr.connection_id   = CONN_ID;
            hdr.sequence_number = seq_num;
            hdr.payload_size    = (uint16_t)bytes;
            hdr.is_last_packet  = (data_file.peek() == EOF);

            // ML / heuristic path selection
            update_from_control_file();
            int path_id = choose_path();
            hdr.path_id = (uint8_t)path_id;

            int          tfd   = (path_id == 0) ? sock_a : sock_b;
            sockaddr_in  tdest = (path_id == 0) ? dest_a : dest_b;
            path_states[path_id].queue_len++;

            int pkt_size = sizeof(QuicHeader) + bytes;
            vector<char> pkt(pkt_size);
            memcpy(pkt.data(),                   &hdr,  sizeof(QuicHeader));
            memcpy(pkt.data() + sizeof(QuicHeader), fbuf, bytes);

            sendto(tfd, pkt.data(), pkt_size, 0,
                   (sockaddr*)&tdest, sizeof(tdest));

            // Record for retransmit / ACK tracking
            {
                lock_guard<mutex> lg(ack_mutex);
                unacked_packets[seq_num] = {
                    pkt, steady_clock::now(), tfd, tdest, path_id, 0
                };
            }

            // CSV log
            {
                lock_guard<mutex> lc(csv_mutex);
                if (csv_file.is_open()) {
                    csv_file
                        << duration_cast<milliseconds>(
                               steady_clock::now().time_since_epoch()).count()
                        << ",SENT," << seq_num
                        << "," << (path_id == 0 ? "Path A" : "Path B")
                        << ",0\n";
                    csv_file.flush();
                }
            }

            cout << "→ Pkt " << seq_num
                 << "  Path " << (path_id == 0 ? "A" : "B")
                 << "  " << bytes << "B"
                 << "  mode=" << MODE_NAMES[min(sched_mode, 3)]
                 << "  ε=" << g_ql.epsilon << "\n";

            seq_num++;
            usleep(1'000);   // 1 ms inter-packet gap
        }

        // 7. All packets sent — set file_sent so threads know to wind down,
        //    then wait up to 3 s for remaining ACKs.
        file_sent = true;
        {
            auto deadline = steady_clock::now() + seconds(3);
            while (steady_clock::now() < deadline) {
                {
                    lock_guard<mutex> lg(ack_mutex);
                    if (unacked_packets.empty()) break;
                }   // release lock BEFORE sleeping so ACK threads can erase
                this_thread::sleep_for(milliseconds(50));
            }
        }

        // 8. Join threads — they will exit within one 50 ms recv timeout cycle
        ack_a.join();
        ack_b.join();
        retx.join();

        double elapsed_ms = duration<double, milli>(
            steady_clock::now() - t_start).count();

        // 9. Save updated Q-table
        if (sched_mode == 3)
            g_ql.save("q_table_trained.json");

        {
            lock_guard<mutex> lc(csv_mutex);
            csv_file.close();
        }

        // 10. Summary
        cout << "\n╔══════════════════════════════════════════════════════╗\n";
        cout << "║  TRANSFER #" << transfer_count << " COMPLETE\n";
        printf("║  Time      : %.1f ms\n", elapsed_ms);
        printf("║  Scheduler : %s\n", MODE_NAMES[min(sched_mode, 3)]);
        printf("║  Q-states  : %zu  Q-updates: %zu\n",
               g_ql.Q.size(), g_ql.q_updates);
        cout << "╚══════════════════════════════════════════════════════╝\n";
        cout << "--- CLIENT READY FOR NEXT TRANSFER ---\n\n";
    }

    return 0;
}
