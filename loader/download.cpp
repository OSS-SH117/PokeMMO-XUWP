#include "download.h"

#include <chrono>
#include <stdexcept>

#include "../src/journal.h"
#include "../src/platform.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Web.Http.h>
#include <winrt/Windows.Web.Http.Filters.h>
#include <winrt/Windows.Web.Http.Headers.h>

using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Storage::Streams;
using namespace winrt::Windows::Web::Http;
using namespace winrt::Windows::Web::Http::Filters;

namespace {

// The download button of https://pokemmo.com/en/downloads/portable/. It leads to the current file, with its revision: ...zip?r=36702
constexpr const wchar_t* WEBSITE = L"https://pokemmo.com/download_file/1/";
constexpr const wchar_t* FILE_SERVER = L"dl.pokemmo.com";
constexpr uint64_t SIZE_MAX_ACCEPTED = 1ull << 30;
constexpr std::chrono::seconds SILENCE_MAX{30};
constexpr int ATTEMPTS = 6;

// The file was replaced on the server: what was already downloaded is useless.
struct Replaced : std::runtime_error {
    Replaced() : std::runtime_error("the file changed on the server during the download: try again") {}
};

template <typename Operation>
auto finish(const Operation& operation) {
    if (operation.wait_for(SILENCE_MAX) == AsyncStatus::Started) {
        operation.Cancel();
        throw std::runtime_error("the server does not answer");
    }
    return operation.GetResults();
}

// HTTPS certificates are checked by the system. Redirections are not followed, to choose which server is contacted.
HttpClient createClient() {
    HttpBaseProtocolFilter filter;
    filter.AllowAutoRedirect(false);
    filter.AllowUI(false);
    filter.AutomaticDecompression(false);
    filter.CacheControl().ReadBehavior(HttpCacheReadBehavior::MostRecent);
    filter.CacheControl().WriteBehavior(HttpCacheWriteBehavior::NoCache);
    HttpClient client(filter);
    client.DefaultRequestHeaders().UserAgent().TryParseAdd(L"PokeMMO-XUWP");
    return client;
}

HttpResponseMessage request(const HttpClient& client, const std::wstring& address, const std::wstring& range) {
    const HttpRequestMessage message(HttpMethod::Get(), Uri(address));
    if (!range.empty()) message.Headers().TryAppendWithoutValidation(L"Range", range);
    return finish(client.SendRequestAsync(message, HttpCompletionOption::ResponseHeadersRead));
}

std::wstring tagOf(const HttpResponseMessage& response) {
    const auto headers = response.Headers();
    return headers.HasKey(L"ETag") ? std::wstring(headers.Lookup(L"ETag")) : std::wstring();
}

// Asks for the file from `start`, and checks that the answer is this part of the same file.
HttpResponseMessage requestPart(const HttpClient& client, const std::wstring& address, uint64_t start, const std::wstring& ending, uint64_t& total) {
    const HttpResponseMessage response = request(client, address, L"bytes=" + std::to_wstring(start) + L"-" + ending);
    const int status = static_cast<int>(response.StatusCode());
    if (status != 206) throw std::runtime_error(format("the server answered %d", status));
    const auto range = response.Content().Headers().ContentRange();
    if (!range || !range.Length() || !range.FirstBytePosition() || range.FirstBytePosition().Value() != start)
        throw std::runtime_error("unexpected answer from the server");
    total = range.Length().Value();
    return response;
}

}  // namespace

namespace download {

Remote latest() {
    const HttpClient client = createClient();
    const HttpResponseMessage page = request(client, WEBSITE, {});
    const int status = static_cast<int>(page.StatusCode());
    const Uri target = page.Headers().Location();
    if (status < 300 || status > 399 || !target) throw std::runtime_error(format("pokemmo.com answered %d instead of the download address", status));
    if (target.SchemeName() != L"https" || target.Host() != FILE_SERVER) throw std::runtime_error("pokemmo.com now gives another download server: the loader must be updated");

    Remote r;
    r.address = std::wstring(target.AbsoluteUri());
    for (const auto& parameter : target.QueryParsed())
        if (parameter.Name() == L"r") r.revision = static_cast<int>(wcstol(parameter.Value().c_str(), nullptr, 10));
    r.tag = tagOf(requestPart(client, r.address, 0, L"0", r.byteSize));
    if (r.byteSize == 0 || r.byteSize > SIZE_MAX_ACCEPTED) throw std::runtime_error("unexpected file size");
    return r;
}

std::vector<uint8_t> fetch(const Remote& remote, update::Progress& progress) {
    std::vector<uint8_t> bytes;
    bytes.reserve(static_cast<size_t>(remote.byteSize));
    progress.done = 0;
    progress.total = remote.byteSize;
    const HttpClient client = createClient();
    const Buffer buffer(1u << 20);

    int failures = 0;
    const auto failed = [&](const std::string& cause) {
        journal::line(format("    download interrupted at %zu bytes: ", bytes.size()) + cause);
        if (++failures == ATTEMPTS) throw std::runtime_error("download interrupted: " + cause);
        for (int i = 0; i < 20 && !progress.cancelled; ++i) Sleep(100);
    };
    while (bytes.size() < remote.byteSize) {
        if (progress.cancelled) throw std::runtime_error("cancelled");
        try {
            uint64_t total = 0;
            const HttpResponseMessage response = requestPart(client, remote.address, bytes.size(), {}, total);
            if (total != remote.byteSize || tagOf(response) != remote.tag) throw Replaced();
            const IInputStream stream = finish(response.Content().ReadAsInputStreamAsync());
            while (bytes.size() < remote.byteSize && !progress.cancelled) {
                const IBuffer part = finish(stream.ReadAsync(buffer, buffer.Capacity(), InputStreamOptions::Partial));
                if (part.Length() == 0) throw std::runtime_error("connection closed by the server");
                if (part.Length() > remote.byteSize - bytes.size()) throw Replaced();
                bytes.insert(bytes.end(), part.data(), part.data() + part.Length());
                progress.done = bytes.size();
                failures = 0;
            }
        } catch (const Replaced&) {
            throw;
        } catch (const winrt::hresult_error& e) {
            failed(format("error %08x", static_cast<unsigned>(static_cast<int32_t>(e.code()))));
        } catch (const std::exception& e) {
            failed(e.what());
        }
    }
    return bytes;
}

}  // namespace download
