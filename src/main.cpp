#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <errno.h>
#include <fcntl.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace std::chrono_literals;

static void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [--share=//host/share] [--mountpoint=/mnt/cifs]\\n"
              << "  --options=opts (comma-separated CIFS mount options)\\n"
              << "  --testfile=path/within/share (file to read/write)\\n"
              << "  --mode=read|write (default read)\\n"
              << "  --iterations=N (default 1)\\n"
              << "  --chunk=bytes (default 65536)\\n"
              << "  --localdest=/tmp/out (for read mode)\\n"
              << "  --keep-mounted (don't umount at end)\\n";
}

static std::string run_command_capture(const std::string& cmd, int& exit_code) {
    std::string full = cmd + " 2>&1";
    FILE* pipe = popen(full.c_str(), "r");
    if (!pipe) {
        exit_code = -1;
        return "popen failed";
    }
    char buffer[256];
    std::string result;
    while (fgets(buffer, sizeof(buffer), pipe)) result += buffer;
    int rc = pclose(pipe);
    if (WIFEXITED(rc)) exit_code = WEXITSTATUS(rc);
    else exit_code = rc;
    return result;
}

static bool do_mount(const std::string& share, const std::string& mountpoint, const std::string& opts) {
    std::string cmd = "mount -t cifs " + share + " " + mountpoint;
    if (!opts.empty()) cmd += " -o " + opts;
    int code;
    auto start = std::chrono::steady_clock::now();
    std::string out = run_command_capture(cmd, code);
    auto dur = std::chrono::steady_clock::now() - start;
    std::cout << "[mount] cmd='" << cmd << "' exit=" << code << " time_ms="
              << std::chrono::duration_cast<std::chrono::milliseconds>(dur).count() << "\\n";
    if (!out.empty()) std::cout << "[mount] output:\n" << out << "\n";
    return code == 0;
}

static bool do_umount(const std::string& mountpoint) {
    std::string cmd = "sudo umount " + mountpoint +"-p hz1yr...@A";
    int code;
    std::string out = run_command_capture(cmd, code);
    std::cout << "[umount] cmd='" << cmd << "' exit=" << code << "\n";
    if (!out.empty()) std::cout << "[umount] output:\n" << out << "\n";
    return code == 0;
}

static void read_test(const std::string& path, const std::string& localdest, int iterations, size_t chunk) {
    std::cout << "[read_test] opening: " << path << "\n";
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) { std::perror("open source"); return; }

    int outfd = open(localdest.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0644);
    //if (outfd < 0) { std::perror("open dest"); close(fd); return; }

    std::unique_ptr<char[]> buf(new char[chunk]);
    ssize_t total = 0;
    for (int it = 0; it < iterations; ++it) {
        std::cout << "[read_test] iteration " << it+1 << " start\n";
        while (true) {
            auto t0 = std::chrono::steady_clock::now();
            ssize_t r = read(fd, buf.get(), chunk);
            auto t1 = std::chrono::steady_clock::now();
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
            if (r > 0) {
                total += r;
                ssize_t w = write(outfd, buf.get(), r);
                if (w < 0) {
                    std::perror("write dest");
                    close(fd); close(outfd); return;
                }
                std::cout << "[read] read=" << r << " time_ms=" << ms << "\n";
            } else if (r == 0) {
                std::cout << "[read] EOF\n";
                break;
            } else { // r < 0
                std::cout << "[read] error r=-1 errno=" << errno << " (" << strerror(errno) << ") time_ms=" << ms << "\n";
                // on interrupt, retry; on other errors, stop
                if (errno == EINTR) continue;
                break;
            }
        }
        // Seek to start for next iteration
        lseek(fd, 0, SEEK_SET);
        lseek(outfd, 0, SEEK_SET);
        ftruncate(outfd, 0);
    }

    std::cout << "[read_test] total bytes transferred: " << total << "\n";
    close(fd);
    close(outfd);
}

static void write_test(const std::string& path, int iterations, size_t chunk) {
    std::cout << "[write_test] writing to: " << path << "\n";
    int fd = open(path.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0644);
    if (fd < 0) { std::perror("open dest"); return; }

    std::unique_ptr<char[]> buf(new char[chunk]);
    memset(buf.get(), 'A', chunk);

    for (int it = 0; it < iterations; ++it) {
        std::cout << "[write_test] iteration " << it+1 << " start\n";
        ssize_t written = 0;
        for (int k = 0; k < 10; ++k) {
            auto t0 = std::chrono::steady_clock::now();
            ssize_t w = write(fd, buf.get(), chunk);
            auto t1 = std::chrono::steady_clock::now();
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
            if (w < 0) {
                std::cout << "[write] error errno=" << errno << " (" << strerror(errno) << ") time_ms=" << ms << "\n";
                break;
            }
            written += w;
            std::cout << "[write] wrote=" << w << " time_ms=" << ms << "\n";
        }
        fsync(fd);
        std::cout << "[write_test] iteration done wrote_total=" << written << "\n";
    }

    close(fd);
}

int main(int argc, char** argv) {
    // Hardcoded parameters (no external arguments)
    std::string share = "//192.168.31.157/testmt"; // Windows share (use IP to avoid name resolution issues)
    std::string mountpoint = "/tmp/mnt_cifs"; // use a user-writable mountpoint to avoid permission problems
    std::string testfile = "test.dat";
    std::string mode = "read"; // or "write"
    std::string localdest = "/tmp/cifs_copy.out";
    int iterations = 1;
    size_t chunk = 64*1024;
    bool keep_mounted = false;

    // Mount options: prefer credentials file in $HOME/.smbcredentials, otherwise fall back to embedded test user
    std::string options;
    const char* home = getenv("HOME");
    std::string cred_path = (home ? std::string(home) + "/.smbcredentials" : "");
    if (!cred_path.empty() && access(cred_path.c_str(), R_OK) == 0) {
        options = "credentials=" + cred_path + ",vers=1.0,timeo=50,retrans=5,uid=1000,gid=1000,file_mode=0644,dir_mode=0755,hard";
        std::cout << "[main] using credentials file: " << cred_path << "\n";
    } else {
        // WARNING: embedding passwords in source is insecure. This fallback exists for quick testing only.
        std::string user = "testmount";
        std::string pass = "test";
        options = "username=" + user + ",password=" + pass + ",vers=1.0,timeo=50,retrans=5,uid=1000,gid=1000,file_mode=0644,dir_mode=0755,hard";
        std::cout << "[main] no credentials file found; using embedded username/password fallback (insecure)\n";
    }

    // Ensure mountpoint exists
    struct stat st;
    if (stat(mountpoint.c_str(), &st) != 0) {
        if (mkdir(mountpoint.c_str(), 0755) != 0) {
            std::perror("mkdir mountpoint");
            return 1;
        }
    }

    std::cout << "[main] mount share=" << share << " -> " << mountpoint << " options='" << options << "'\n";
    bool ok = do_mount(share, mountpoint, options);
    if (!ok) {
        std::cerr << "mount failed, exiting\n";
        return 2;
    }

    std::string fullpath = mountpoint + "/" + testfile;
    if (mode == "read") {
        read_test(fullpath, localdest, iterations, chunk);
    } else if (mode == "write") {
        write_test(fullpath, iterations, chunk);
    } else {
        std::cerr << "Unknown mode: " << mode << "\n";
    }

    if (!keep_mounted) {
        do_umount(mountpoint);
    } else {
        std::cout << "[main] --keep-mounted set; leaving mountpoint mounted\n";
    }

    return 0;}
