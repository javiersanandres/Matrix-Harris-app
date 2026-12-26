// Updates from end to end, against a web server of this program's own: what is
// offered, and that nothing is ever run that the publisher has not signed.
//
// Run them after bringing a newer WinSparkle (see ../README.md). They keep the
// settings in memory (the user's are not touched) and never run anything: the
// "installer" is a text, taken by a callback.

#include "winsparkle.h"
#include "winsparkle-ui.h"

#include <ed25519.h>
#include <gtest/gtest.h>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

    using namespace std::chrono_literals;

    // ── Signing ───────────────────────────────────────────────────────────────

    struct Key {
        unsigned char pub[32], priv[64];
        Key() { unsigned char seed[32]; ed25519_create_seed(seed); ed25519_create_keypair(pub, priv, seed); }
    };

    std::string base64(const unsigned char* data, size_t size) {
        DWORD length = 0;
        CryptBinaryToStringA(data, DWORD(size), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &length);
        std::string out(length, '\0');
        CryptBinaryToStringA(data, DWORD(size), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, out.data(), &length);
        out.resize(length);
        return out;
    }

    std::string sign(const std::string& what, const Key& key) {
        unsigned char signature[64];
        ed25519_sign(signature, reinterpret_cast<const unsigned char*>(what.data()), what.size(), key.pub, key.priv);
        return base64(signature, sizeof(signature));
    }

    // ── Web server ────────────────────────────────────────────────────────────

    struct Reply {
        std::string body;
        std::string headers;        // extra ones, each ended in \r\n
        size_t cut_at = SIZE_MAX;   // hangs up after sending this much
        int pause_ms = 0;           // between pieces of 1 KB
        int status = 200;
    };

    class Server {
    public:
        Server() {
            WSADATA data;
            WSAStartup(MAKEWORD(2, 2), &data);
            listener_ = socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in at{};
            at.sin_family = AF_INET;
            at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            bind(listener_, reinterpret_cast<sockaddr*>(&at), sizeof(at));
            listen(listener_, 8);
            int size = sizeof(at);
            getsockname(listener_, reinterpret_cast<sockaddr*>(&at), &size);
            port_ = ntohs(at.sin_port);
            thread_ = std::thread([this] { serve(); });
        }
        ~Server() {
            stopping_ = true;
            closesocket(listener_);
            thread_.join();
            WSACleanup();
        }
        std::string url(const std::string& path) const { return "http://127.0.0.1:" + std::to_string(port_) + path; }
        void set(const std::string& path, Reply reply) {
            std::lock_guard lock(mutex_);
            replies_[path] = std::move(reply);
        }

    private:
        void serve() {
            while (!stopping_) {
                const SOCKET client = accept(listener_, nullptr, nullptr);
                if (client == INVALID_SOCKET) return;
                answer(client);
                shutdown(client, SD_SEND);
                closesocket(client);
            }
        }
        void answer(SOCKET client) {
            std::string request;
            char buffer[2048];
            while (request.find("\r\n\r\n") == std::string::npos) {
                const int n = recv(client, buffer, sizeof(buffer), 0);
                if (n <= 0) return;
                request.append(buffer, n);
            }
            const size_t from = request.find(' ') + 1;
            const std::string path = request.substr(from, request.find(' ', from) - from);
            Reply reply;
            {
                std::lock_guard lock(mutex_);
                const auto found = replies_.find(path);
                if (found != replies_.end()) reply = found->second;
                else reply.status = 404;
            }
            const std::string head = "HTTP/1.1 " + std::to_string(reply.status) + " X\r\nContent-Length: "
                + std::to_string(reply.body.size()) + "\r\nConnection: close\r\n" + reply.headers + "\r\n";
            send(client, head.data(), int(head.size()), 0);
            const size_t end = std::min(reply.cut_at, reply.body.size());
            for (size_t at = 0; at < end && !stopping_;) {
                const size_t piece = std::min<size_t>(reply.pause_ms ? 1024 : 65536, end - at);
                const int n = send(client, reply.body.data() + at, int(piece), 0);
                if (n <= 0) return;
                at += n;
                if (reply.pause_ms) std::this_thread::sleep_for(std::chrono::milliseconds(reply.pause_ms));
            }
        }

        SOCKET listener_;
        unsigned short port_ = 0;
        std::atomic<bool> stopping_{ false };
        std::mutex mutex_;
        std::map<std::string, Reply> replies_;
        std::thread thread_;
    };

    // ── What the app is told ──────────────────────────────────────────────────

    struct Heard {
        std::mutex mutex;
        std::condition_variable changed;
        int none = 0, found = 0, downloaded = 0, failed = 0;
        bool in_download = false, bad_signature = false;
        std::string version, notes, web_page;
        size_t got = 0, total = 0;

        void tell(const std::function<void()>& what) {
            { std::lock_guard lock(mutex); what(); }
            changed.notify_all();
        }
        bool wait(const std::function<bool()>& until, std::chrono::milliseconds most = 10s) {
            std::unique_lock lock(mutex);
            return changed.wait_for(lock, most, until);
        }
    };
    Heard* g_heard = nullptr;

    std::map<std::string, std::wstring> g_settings; // instead of the registry

    // The file run_installer was about to run, and what was done to it then.
    std::wstring g_run;
    std::string g_ran_content;
    bool g_could_be_changed = false;
    int __cdecl takeInstaller(const wchar_t* file) {
        g_run = file;
        std::ifstream in(std::filesystem::path(file), std::ios::binary);
        g_ran_content.assign(std::istreambuf_iterator<char>(in), {});
        const HANDLE h = CreateFileW(file, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        g_could_be_changed = h != INVALID_HANDLE_VALUE;
        if (g_could_be_changed) CloseHandle(h);
        return 1;
    }

    class Updates : public ::testing::Test {
    protected:
        void SetUp() override {
            g_heard = &heard;
            g_settings.clear();
            g_run.clear();
            g_ran_content.clear();
            static win_sparkle_config_methods_t memory = {
                [](const char* name, wchar_t* buffer, size_t length, void*) -> int {
                    const auto at = g_settings.find(name);
                    if (at == g_settings.end()) return 0;
                    wcsncpy_s(buffer, length, at->second.c_str(), _TRUNCATE);
                    return 1;
                },
                [](const char* name, const wchar_t* value, void*) { g_settings[name] = value; },
                [](const char* name, void*) { g_settings.erase(name); },
                nullptr };
            win_sparkle_set_config_methods(&memory);
            win_sparkle_set_app_details(L"Test", L"Test", L"1.0.1");
            win_sparkle_set_appcast_url(server.url("/appcast.xml").c_str());
            ASSERT_EQ(win_sparkle_set_eddsa_public_key(base64(publisher.pub, 32).c_str()), 1);
            win_sparkle_set_user_run_installer_callback(takeInstaller);
            win_sparkle_ui_t ui = {};
            ui.no_update = [] { g_heard->tell([] { ++g_heard->none; }); };
            ui.update_found = [](const char* version, const char* notes, const char* page, int) {
                g_heard->tell([&] { ++g_heard->found; g_heard->version = version; g_heard->notes = notes; g_heard->web_page = page; });
            };
            ui.failed = [](int in_download, int bad_signature) {
                g_heard->tell([&] { ++g_heard->failed; g_heard->in_download = in_download; g_heard->bad_signature = bad_signature; });
            };
            ui.progress = [](size_t got, size_t total) { g_heard->tell([&] { g_heard->got = got; g_heard->total = total; }); };
            ui.downloaded = [] { g_heard->tell([] { ++g_heard->downloaded; }); };
            win_sparkle_set_ui(&ui);
        }
        void TearDown() override {
            win_sparkle_cancel_download();
            win_sparkle_set_ui(nullptr);
        }

        void publish(const std::string& version, const std::string& signature, const std::string& file = "/setup.exe") {
            const std::string signed_with = signature.empty() ? "" : " sparkle:edSignature=\"" + signature + "\"";
            Reply reply;
            reply.body = "<?xml version=\"1.0\" encoding=\"utf-8\"?><rss version=\"2.0\" "
                "xmlns:sparkle=\"http://www.andymatuschak.org/xml-namespaces/sparkle\"><channel><item>"
                "<title>T</title><description><![CDATA[<p>Mejoras y más</p>]]></description><enclosure url=\"" + server.url(file)
                + "\" sparkle:version=\"" + version + "\" sparkle:os=\"windows\"" + signed_with
                + " length=\"1\" type=\"application/octet-stream\"/></item></channel></rss>";
            server.set("/appcast.xml", reply);
        }
        // Published, found and asked for.
        void askFor(const std::string& signature, Reply setup, const std::string& file = "/setup.exe") {
            server.set(file, std::move(setup));
            publish("1.1.0", signature, file);
            win_sparkle_check_update_with_ui();
            ASSERT_TRUE(heard.wait([&] { return heard.found == 1; }));
            ASSERT_EQ(win_sparkle_download("1.1.0"), 1);
        }
        void expectRefused(bool bad_signature) {
            ASSERT_TRUE(heard.wait([&] { return heard.failed + heard.downloaded > 0; }));
            EXPECT_EQ(heard.downloaded, 0);
            EXPECT_TRUE(heard.in_download);
            EXPECT_EQ(heard.bad_signature, bad_signature);
            EXPECT_EQ(win_sparkle_run_installer(), 0);
            EXPECT_TRUE(g_run.empty());
        }
        std::filesystem::path folder() const {
            const auto at = g_settings.find("UpdateTempDir");
            return at == g_settings.end() ? std::filesystem::path() : std::filesystem::path(at->second);
        }

        Key publisher;
        Server server;
        Heard heard;
        const std::string installer = std::string(300000, 'x') + "the installer";
    };

    // ── What is offered ───────────────────────────────────────────────────────

    TEST_F(Updates, ANewerVersionIsOffered) {
        publish("1.1.0", "x");
        win_sparkle_check_update_with_ui();
        ASSERT_TRUE(heard.wait([&] { return heard.found == 1; }));
        EXPECT_EQ(heard.version, "1.1.0");
        EXPECT_EQ(heard.notes, "<p>Mejoras y m\xC3\xA1s</p>");
        EXPECT_EQ(heard.web_page, "");
    }

    TEST_F(Updates, TheSameOrAnOlderVersionIsNot) {
        for (const char* version : { "1.0.1", "1.0.0", "0.9.9" }) {
            publish(version, "x");
            const int before = heard.none;
            win_sparkle_check_update_with_ui();
            ASSERT_TRUE(heard.wait([&] { return heard.none == before + 1; })) << version;
        }
        EXPECT_EQ(heard.found, 0);
    }

    TEST_F(Updates, ASkippedVersionIsOnlyOfferedWhenAsked) {
        publish("1.1.0", "x");
        win_sparkle_skip_version("1.1.0");
        win_sparkle_check_update_without_ui(); // as the daily check
        ASSERT_TRUE(heard.wait([&] { return heard.none == 1; }));
        win_sparkle_check_update_with_ui();
        ASSERT_TRUE(heard.wait([&] { return heard.found == 1; }));
        publish("1.2.0", "x");
        win_sparkle_check_update_without_ui(); // the next one is mentioned again
        ASSERT_TRUE(heard.wait([&] { return heard.found == 2; }));
    }

    TEST_F(Updates, AMissingOrDamagedUpdateFileIsAnError) {
        win_sparkle_check_update_with_ui(); // 404
        ASSERT_TRUE(heard.wait([&] { return heard.failed == 1; }));
        EXPECT_FALSE(heard.in_download);
        Reply broken;
        broken.body = "<?xml version=\"1.0\"?><rss><channel><item>";
        server.set("/appcast.xml", broken);
        win_sparkle_check_update_with_ui();
        ASSERT_TRUE(heard.wait([&] { return heard.failed == 2; }));
        EXPECT_FALSE(heard.in_download);
        EXPECT_EQ(heard.found, 0);
    }

    // ── What is run ───────────────────────────────────────────────────────────

    TEST_F(Updates, ASignedInstallerIsRun) {
        askFor(sign(installer, publisher), { installer });
        ASSERT_TRUE(heard.wait([&] { return heard.downloaded == 1; }));
        EXPECT_EQ(heard.failed, 0);
        EXPECT_EQ(heard.total, installer.size());
        EXPECT_EQ(win_sparkle_run_installer(), 1);
        EXPECT_EQ(g_ran_content, installer);
        EXPECT_FALSE(g_could_be_changed) << "another program could swap it before it starts";
    }

    TEST_F(Updates, AnAlteredInstallerIsRefused) {
        std::string altered = installer;
        altered[altered.size() / 2] ^= 1; // one bit
        askFor(sign(installer, publisher), { altered });
        expectRefused(true);
        EXPECT_FALSE(std::filesystem::exists(folder())) << "it is deleted";
    }

    TEST_F(Updates, AnInstallerSignedWithAnotherKeyIsRefused) {
        const Key other;
        askFor(sign(installer, other), { installer });
        expectRefused(true);
    }

    TEST_F(Updates, AnInstallerWithNoSignatureIsRefused) {
        askFor("", { installer });
        expectRefused(true);
    }

    TEST_F(Updates, ASignatureThatIsNotOneIsRefused) {
        askFor(base64(reinterpret_cast<const unsigned char*>("short"), 5), { installer });
        expectRefused(true);
    }

    TEST_F(Updates, ADownloadCutShortIsRefused) {
        Reply cut{ installer };
        cut.cut_at = installer.size() / 2;
        askFor(sign(installer, publisher), cut);
        expectRefused(false); // not an alarm: the connection broke
    }

    TEST_F(Updates, AMissingInstallerIsAnError) {
        Reply missing;
        missing.status = 404;
        askFor(sign(installer, publisher), missing);
        expectRefused(false);
    }

    // Between the end of the download and "Instalar ahora", which may be hours,
    // nobody changes it or takes it away: not even another copy of the app,
    // which clears away the last download as it starts.
    TEST_F(Updates, AnInstallerWaitingToBeRunIsLeftAlone) {
        askFor(sign(installer, publisher), { installer });
        ASSERT_TRUE(heard.wait([&] { return heard.downloaded == 1; }));
        const auto file = folder() / "setup.exe";
        ASSERT_TRUE(std::filesystem::exists(file));
        EXPECT_FALSE(std::ofstream(file, std::ios::binary | std::ios::app).is_open());
        std::error_code error;
        std::filesystem::rename(file, folder() / "other.exe", error);
        EXPECT_TRUE(error);
        win_sparkle_set_automatic_check_for_updates(0);
        win_sparkle_init(); // as the other copy does
        ASSERT_TRUE(std::filesystem::exists(file));
        EXPECT_EQ(win_sparkle_run_installer(), 1);
        EXPECT_EQ(g_ran_content, installer);
        // Given up, it goes.
        win_sparkle_cancel_download();
        EXPECT_FALSE(std::filesystem::exists(file));
        EXPECT_EQ(win_sparkle_run_installer(), 0);
    }

    TEST_F(Updates, AnUpdateFileWithoutEndIsAnError) {
        server.set("/appcast.xml", { std::string(20 * 1024 * 1024, ' ') });
        win_sparkle_check_update_with_ui();
        ASSERT_TRUE(heard.wait([&] { return heard.failed + heard.found + heard.none > 0; }));
        EXPECT_EQ(heard.failed, 1);
    }

    // The server names the file: it must stay in the folder made for it.
    TEST_F(Updates, TheServerCannotChooseAnotherFolder) {
        const auto outside = std::filesystem::temp_directory_path() / "winsparkle_test_escaped.exe";
        std::filesystem::remove(outside);
        const std::string absolute = outside.string();
        for (const std::string& name : { std::string("..\\winsparkle_test_escaped.exe"),
                 std::string("../winsparkle_test_escaped.exe"), absolute, std::string("..") }) {
            Reply reply{ installer };
            reply.headers = std::string("Content-Disposition: attachment; filename=\"") + name + "\"\r\n";
            heard.found = heard.failed = heard.downloaded = 0;
            askFor(sign(installer, publisher), reply);
            ASSERT_TRUE(heard.wait([&] { return heard.failed + heard.downloaded > 0; }));
            EXPECT_FALSE(std::filesystem::exists(outside)) << name;
            win_sparkle_cancel_download();
        }
        std::filesystem::remove(outside);
    }

    // A header that ends in the opening quote.
    TEST_F(Updates, AnUnfinishedFileNameIsAnError) {
        Reply reply{ installer };
        reply.headers = "Content-Disposition: attachment; filename=\"\r\n";
        askFor(sign(installer, publisher), reply);
        ASSERT_TRUE(heard.wait([&] { return heard.failed + heard.downloaded > 0; }));
        EXPECT_EQ(heard.downloaded, 0);
    }

    // ── Cancelling ────────────────────────────────────────────────────────────

    TEST_F(Updates, ACancelledDownloadLeavesNothing) {
        Reply slow{ installer };
        slow.pause_ms = 20; // six seconds in all
        askFor(sign(installer, publisher), slow);
        ASSERT_TRUE(heard.wait([&] { return heard.got > 0; }));
        const auto where = folder();
        EXPECT_TRUE(std::filesystem::exists(where));
        const auto start = std::chrono::steady_clock::now();
        win_sparkle_cancel_download();
        EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
        EXPECT_FALSE(std::filesystem::exists(where));
        EXPECT_FALSE(heard.wait([&] { return heard.failed + heard.downloaded > 0; }, 300ms)) << "not told as an error";
        EXPECT_EQ(win_sparkle_run_installer(), 0);
    }

    TEST_F(Updates, OnlyTheVersionShownIsDownloaded) {
        publish("1.1.0", "x");
        win_sparkle_check_update_with_ui();
        ASSERT_TRUE(heard.wait([&] { return heard.found == 1; }));
        publish("1.2.0", "x");
        win_sparkle_check_update_without_ui();
        ASSERT_TRUE(heard.wait([&] { return heard.found == 2; }));
        EXPECT_EQ(win_sparkle_download("1.1.0"), 0);
    }

    TEST_F(Updates, NobodyIsToldOnceTheAppLeaves) {
        Reply slow{ installer };
        slow.pause_ms = 5;
        askFor(sign(installer, publisher), slow);
        ASSERT_TRUE(heard.wait([&] { return heard.got > 0; }));
        win_sparkle_set_ui(nullptr);
        size_t then;
        { std::lock_guard lock(heard.mutex); then = heard.got; }
        std::this_thread::sleep_for(250ms);
        EXPECT_EQ(heard.got, then);
        win_sparkle_cleanup();
    }

    // Last: there is no way to take the key back out.
    TEST(PublicKey, AWrongOneIsNotAccepted) {
        EXPECT_EQ(win_sparkle_set_eddsa_public_key("bm90IGEga2V5"), 0);
        EXPECT_EQ(win_sparkle_set_eddsa_public_key(""), 0);
    }

} // namespace
