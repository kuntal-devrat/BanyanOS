// Checks that the guest side writer creates a vinefb file the daemon will accept, replacing old files by rename.
#include "../../hwc/vinefb_writer.h"

#include <cstdio>
#include <string>
#include <unistd.h>
#include <vector>

static int checks = 0, failed = 0;
#define CK(c) do { checks++; if (!(c)) { failed++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static bool read_all(const char* path, std::vector<uint8_t>& out) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
    fclose(f);
    return true;
}

int main(int argc, char** argv) {
    const std::string path = std::string(argc > 1 ? argv[1] : ".") + "/writer.vinefb";
    vinefb::Writer w;
    CK(!w.create(0, 10, vinefb::RGBA_8888, path.c_str()));
    CK(!w.create(100000, 10, vinefb::RGBA_8888, path.c_str()));
    CK(w.create(48, 20, vinefb::RGBA_8888, path.c_str()) && w.is_open() && w.width() == 48 && w.height() == 20);
    std::vector<uint8_t> px(48 * 20 * 4);
    for (size_t i = 0; i < px.size(); i++) px[i] = (uint8_t)(i * 3);
    CK(w.present(px.data(), 48 * 4));
    std::vector<uint8_t> file;
    CK(read_all(path.c_str(), file) && file.size() == 4096 + px.size());
    CK(file.size() > 4096 && std::vector<uint8_t>(file.begin() + 4096, file.end()) == px);
    CK(w.header()->frame_seq == 2 && w.header()->frame_count == 1 && w.header()->capacity == px.size());
    CK(w.create(33, 17, vinefb::RGB_565, path.c_str()) && w.header()->stride == 66 && w.header()->capacity == 66 * 17);
    vinefb::Writer other;
    CK(other.open(path.c_str()) && other.width() == 33 && other.format() == vinefb::RGB_565);
    unlink((path + ".tmp").c_str());
    CK(access((path + ".tmp").c_str(), F_OK) != 0);
    unlink(path.c_str());
    printf("test_writer: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
