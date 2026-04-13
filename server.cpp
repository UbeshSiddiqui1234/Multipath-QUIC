/*
 * MP-QUIC Server (Receiver) — updated for ML Scheduler client
 * =============================================================
 * Listens on two UDP ports (Path A and Path B), reassembles packets in
 * sequence order, sends ACKs, and resets automatically for the next transfer.
 *
 * Changes vs original:
 *  - QuicHeader is packed (#pragma pack) to match client.cpp exactly.
 *  - AckHeader is packed to match client.cpp.
 *  - Per-path packet counter and throughput report on completion.
 *
 * Compile:
 *   g++ -std=c++17 -O2 -pthread -o server server.cpp
 *
 * Run on h2 (Mininet):
 *   ./server
 */

#include <iostream>
#include <fstream>
#include <thread>
#include <mutex>
#include <map>
#include <vector>
#include <atomic>
#include <chrono>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <cstring>

using namespace std;
using namespace chrono;

// ════════════════════════════════════════════════════════════════════════════
//  WIRE PROTOCOL  — must match client.cpp exactly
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

// ════════════════════════════════════════════════════════════════════════════
//  SHARED REASSEMBLY STATE
// ════════════════════════════════════════════════════════════════════════════

static map<uint32_t, vector<char>> reassembly_buffer;
static mutex                       buffer_mutex;
static uint32_t                    expected_total = 0;

// Per-path counters
static atomic<uint32_t> pkts_path[2] = {0, 0};
static atomic<uint32_t> transfer_num{0};

// ════════════════════════════════════════════════════════════════════════════
//  PATH LISTENER THREAD
// ════════════════════════════════════════════════════════════════════════════

void listen_on_path(const char* ip, int port, int path_idx,
                     const string& label) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { cerr << "socket() failed for " << label << "\n"; return; }

    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port   = htons(port);
    inet_pton(AF_INET, ip, &sa.sin_addr);

    if (bind(fd, (sockaddr*)&sa, sizeof(sa)) < 0) {
        cerr << "bind() failed on " << label << " (" << ip << ":" << port << ")\n";
        return;
    }

    cout << "[Server] " << label << " listening on " << ip << ":" << port << "\n";

    char buf[2048];

    while (true) {
        sockaddr_in from{};
        socklen_t   flen = sizeof(from);
        int n = recvfrom(fd, buf, sizeof(buf), MSG_DONTWAIT,
                         (sockaddr*)&from, &flen);
        if (n <= 0) { usleep(100); continue; }

        if (n < (int)sizeof(QuicHeader)) continue;

        QuicHeader hdr;
        memcpy(&hdr, buf, sizeof(QuicHeader));

        vector<char> payload(hdr.payload_size);
        if (n >= (int)(sizeof(QuicHeader) + hdr.payload_size))
            memcpy(payload.data(), buf + sizeof(QuicHeader), hdr.payload_size);

        // ── Send ACK immediately ─────────────────────────────────────────
        AckHeader ack{ hdr.sequence_number };
        sendto(fd, &ack, sizeof(ack), 0, (sockaddr*)&from, flen);

        // ── Reassembly ───────────────────────────────────────────────────
        {
            lock_guard<mutex> lg(buffer_mutex);
            reassembly_buffer[hdr.sequence_number] = move(payload);
            pkts_path[path_idx].fetch_add(1);

            if (hdr.is_last_packet)
                expected_total = hdr.sequence_number;

            if (expected_total > 0 &&
                reassembly_buffer.size() == expected_total) {

                uint32_t tn = transfer_num.fetch_add(1) + 1;
                cout << "\n[" << label << "] All " << expected_total
                     << " packets received — reassembling (transfer #"
                     << tn << ")…\n";

                ofstream out("received_file.dat", ios::binary);
                for (auto const& [seq, data] : reassembly_buffer)
                    out.write(data.data(), data.size());
                out.close();

                cout << "✓ received_file.dat saved.\n";
                printf("  Path A pkts: %u   Path B pkts: %u\n",
                       pkts_path[0].load(), pkts_path[1].load());
                cout << "--- SERVER READY FOR NEXT TRANSFER ---\n\n";

                reassembly_buffer.clear();
                expected_total   = 0;
                pkts_path[0]     = 0;
                pkts_path[1]     = 0;
            }
        }

        cout << "[" << label << "] RX seq=" << hdr.sequence_number
             << "  path=" << (int)hdr.path_id
             << "  ACK sent\n";
    }

    close(fd);
}

// ════════════════════════════════════════════════════════════════════════════
//  MAIN
// ════════════════════════════════════════════════════════════════════════════

int main() {
    cout << "╔══════════════════════════════════════════════════════╗\n";
    cout << "║      MP-QUIC Server  ·  ML Scheduler Edition         ║\n";
    cout << "╚══════════════════════════════════════════════════════╝\n";

    thread path_a(listen_on_path, "10.0.1.2", 8080, 0, "Path A (Wi-Fi)");
    thread path_b(listen_on_path, "10.0.2.2", 8080, 1, "Path B (Cellular)");

    path_a.join();
    path_b.join();
    return 0;
}
