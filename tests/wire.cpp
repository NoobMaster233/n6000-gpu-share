// Exercise the stream framing and ACK windows on a LOCAL socketpair only.
#include "../media/wire.hpp"
#include <thread>
#include <iostream>
int main() {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair)) return 1;
    Data input(3 * 112 * 1024 + 7);
    for (size_t i=0; i<input.size(); ++i) input[i]=Byte(i*31);
    bool sent=false;
    std::thread writer([&]() {
        Msg msg{};
        msg.op=Upload;
        sent=writemsg(pair[1], msg, input.data(), input.size());
        close(pair[1]);
    });
    Msg msg{};
    Data output;
    bool ok=readmsg(pair[0], msg, output);
    close(pair[0]);
    writer.join();
    if (!ok || !sent || msg.op!=Upload || input!=output) return 1;
    std::cout << "PASS: local media transport, " << output.size() << " bytes\n";
    return 0;
}
