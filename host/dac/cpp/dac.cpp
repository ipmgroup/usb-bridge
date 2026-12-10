// SPDX-License-Identifier: CC0-1.0
// DAC1 channel 1 (PA4, CN7 pin 9) of the USB IO bridge over libusb, C++17.
// Vendor control requests on EP0, see fw/src/vendor_ctrl.h.
//
// build: g++ -std=c++17 -O2 -Wall dac.cpp -o dac $(pkg-config --cflags --libs libusb-1.0)
// usage: dac info | on [--unbuffered] | off | set VOLTS | code N | ramp [STEPS] [MS]
#include <libusb-1.0/libusb.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

constexpr uint16_t kVid = 0x1d50, kPid = 0x6171;
constexpr uint8_t kOut = 0x40, kIn = 0xc0;  // vendor request to the device
enum : uint8_t { kInfo = 0x10, kEnable = 0x11, kDisable = 0x12, kSet = 0x13, kGet = 0x14 };
constexpr unsigned kTimeoutMs = 1000;

struct Info {
    uint8_t version, channels, bits;
    bool enabled, buffered;
    uint16_t vdda_mv, code;
    uint8_t trim, pin;
};

class Dac {
public:
    Dac() {
        if (libusb_init(&ctx_) != 0) throw std::runtime_error("libusb_init failed");
        h_ = libusb_open_device_with_vid_pid(ctx_, kVid, kPid);
        if (!h_) {
            libusb_exit(ctx_);
            throw std::runtime_error("1d50:6171 not found or no permission (plugdev?)");
        }
    }
    ~Dac() {
        libusb_close(h_);
        libusb_exit(ctx_);
    }
    Dac(const Dac&) = delete;
    Dac& operator=(const Dac&) = delete;

    Info info() {
        uint8_t b[12] = {};
        ctrl(kIn, kInfo, 0, b, sizeof b);
        return Info{b[0], b[1], b[2], (b[3] & 1) != 0, (b[3] & 2) != 0,
                    uint16_t(b[4] | b[5] << 8), uint16_t(b[6] | b[7] << 8), b[8], b[9]};
    }
    void enable(bool buffered) { ctrl(kOut, kEnable, buffered ? 1 : 0); }
    void disable() { ctrl(kOut, kDisable, 0); }
    void set_code(uint16_t code) { ctrl(kOut, kSet, code); }
    uint16_t get_code() {
        uint8_t b[2] = {};
        ctrl(kIn, kGet, 0, b, sizeof b);
        return uint16_t(b[0] | b[1] << 8);
    }
    // returns the code written; volts_out = the voltage that code gives
    uint16_t set_volts(double volts, double& volts_out) {
        double vdda = info().vdda_mv / 1000.0;
        long code = std::lround(volts / vdda * 4095.0);
        code = std::clamp(code, 0L, 4095L);
        set_code(uint16_t(code));
        volts_out = code * vdda / 4095.0;
        return uint16_t(code);
    }

private:
    int ctrl(uint8_t type, uint8_t req, uint16_t value, uint8_t* data = nullptr, uint16_t len = 0) {
        int n = libusb_control_transfer(h_, type, req, value, 0, data, len, kTimeoutMs);
        if (n < 0)
            throw std::runtime_error("request 0x" + std::to_string(req) + ": " + libusb_error_name(n));
        return n;
    }
    libusb_context* ctx_ = nullptr;
    libusb_device_handle* h_ = nullptr;
};

void print_info(const Info& i) {
    std::printf("version %u, %u channel, %u bit, %s, %s, VDDA %u mV, code %u, trim %u, pin PA%u\n",
                i.version, i.channels, i.bits, i.enabled ? "enabled" : "disabled",
                i.buffered ? "buffered" : "unbuffered", i.vdda_mv, i.code, i.trim, i.pin);
}

int usage() {
    std::fprintf(stderr, "usage: dac info | on [--unbuffered] | off | set VOLTS | code N | ramp [STEPS] [MS]\n");
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    std::string cmd = argv[1];
    try {
        Dac d;
        if (cmd == "info") {
            print_info(d.info());
        } else if (cmd == "on") {
            d.enable(!(argc > 2 && std::strcmp(argv[2], "--unbuffered") == 0));
            print_info(d.info());
        } else if (cmd == "off") {
            d.disable();
        } else if (cmd == "code" && argc > 2) {
            d.set_code(uint16_t(std::stoul(argv[2], nullptr, 0)));
            std::printf("code %u\n", d.get_code());
        } else if (cmd == "set" && argc > 2) {
            double v;
            uint16_t code = d.set_volts(std::stod(argv[2]), v);
            std::printf("code %u -> %.3f V (readback %u)\n", code, v, d.get_code());
        } else if (cmd == "ramp") {
            int steps = argc > 2 ? std::stoi(argv[2]) : 64;
            double ms = argc > 3 ? std::stod(argv[3]) : 5;
            auto t0 = std::chrono::steady_clock::now();
            int n = 0;
            for (int pass = 0; pass < 2; pass++)
                for (int i = 0; i <= steps; i++, n++) {
                    int k = pass ? steps - i : i;
                    d.set_code(uint16_t(k * 4095 / steps));
                    std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(ms));
                }
            double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::printf("%d updates in %.2f s\n", n, s);
        } else {
            return usage();
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
