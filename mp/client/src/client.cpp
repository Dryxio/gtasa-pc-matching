// The multiplayer client module's entry points (mp_client.h).
//
// Phase 0: it starts, is called once a frame and stops. With $GTASA_MP_SERVER=host:port it sends the server a probe
// datagram once a second and logs the answers. The probe is plain text and isn't the protocol (mp/README.md).
#include "mp_client.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

using Clock = std::chrono::steady_clock;

const char kProbe[] = "SAO0 probe";
const char kProbeAnswer[] = "SAO0 probe-ack";

int probeSocket = -1;
Clock::time_point lastProbe;
unsigned probesSent = 0;
unsigned answersReceived = 0;

// a connected, non-blocking UDP socket to "host:port", or -1
int OpenProbeSocket(const std::string &address)
{
    size_t colon = address.rfind(':');
    if (colon == std::string::npos) {
        fprintf(stderr, "mp: GTASA_MP_SERVER is not host:port: %s\n", address.c_str());
        return -1;
    }
    std::string host = address.substr(0, colon), port = address.substr(colon + 1);

    addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo *found = nullptr;
    int error = getaddrinfo(host.c_str(), port.c_str(), &hints, &found);
    if (error != 0) {
        fprintf(stderr, "mp: can't resolve %s: %s\n", address.c_str(), gai_strerror(error));
        return -1;
    }
    int fd = -1;
    for (addrinfo *entry = found; entry != nullptr; entry = entry->ai_next) {
        fd = socket(entry->ai_family, entry->ai_socktype, entry->ai_protocol);
        if (fd < 0)
            continue;
        if (connect(fd, entry->ai_addr, entry->ai_addrlen) == 0 && fcntl(fd, F_SETFL, O_NONBLOCK) == 0)
            break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(found);
    if (fd < 0)
        fprintf(stderr, "mp: no socket to %s\n", address.c_str());
    return fd;
}

}  // namespace

void MpClientStart(void)
{
    fprintf(stderr, "mp: client module started\n");
    const char *server = getenv("GTASA_MP_SERVER");
    if (server == nullptr || server[0] == '\0')
        return;
    probeSocket = OpenProbeSocket(server);
    if (probeSocket >= 0)
        fprintf(stderr, "mp: probing %s\n", server);
}

void MpClientFrame(void)
{
    if (probeSocket < 0)
        return;

    char buffer[64];
    for (;;) {
        ssize_t length = recv(probeSocket, buffer, sizeof(buffer), 0);
        if (length < 0)
            break;
        if ((size_t)length == sizeof(kProbeAnswer) - 1 && memcmp(buffer, kProbeAnswer, (size_t)length) == 0) {
            answersReceived++;
            fprintf(stderr, "mp: probe answered (%u of %u)\n", answersReceived, probesSent);
        }
    }

    Clock::time_point now = Clock::now();
    if (probesSent == 0 || now - lastProbe >= std::chrono::seconds(1)) {
        lastProbe = now;
        if (send(probeSocket, kProbe, sizeof(kProbe) - 1, 0) >= 0)
            probesSent++;
    }
}

void MpClientStop(void)
{
    if (probeSocket >= 0) {
        close(probeSocket);
        probeSocket = -1;
    }
    fprintf(stderr, "mp: client module stopped (%u probes sent, %u answered)\n", probesSent, answersReceived);
}
