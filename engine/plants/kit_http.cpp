// HTTPS for the kit's fetch (kit_fetch.hpp httpTransport): WinHTTP, the system's own stack, with its proxy
// settings and its certificates.

#include "engine/plants/kit_fetch.hpp"

#include <windows.h>
#include <winhttp.h>

#include <format>
#include <string>
#include <vector>

namespace fv::plants {

namespace {

/// Poly Haven's API terms ask for a user agent that names the app (and nothing of who uses it)
constexpr wchar_t kAgent[] = L"FigureViewer/1.0";
/// How long a connection and a read may take before it is given up, ms
constexpr int kConnectMs = 15000, kReadMs = 60000;
/// A read's block, bytes
constexpr DWORD kBlock = 1 << 16;

std::wstring wide(const std::string& text) {
  if(text.empty())
    return {};
  const int    n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
  std::wstring out(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n);
  return out;
}

std::string lastError(const char* what) {
  return std::format("{} failed ({})", what, GetLastError());
}

struct Handle {
  HINTERNET h = nullptr;
  Handle()    = default;
  explicit Handle(HINTERNET handle)
      : h(handle) {}
  Handle(const Handle&)            = delete;
  Handle& operator=(const Handle&) = delete;
  ~Handle() {
    if(h)
      WinHttpCloseHandle(h);
  }
  explicit operator bool() const { return h != nullptr; }
};

class WinHttp final : public KitTransport {
public:
  WinHttp()
      : m_session(WinHttpOpen(kAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)) {
    if(m_session)
      WinHttpSetTimeouts(m_session.h, kConnectMs, kConnectMs, kReadMs, kReadMs);
  }

  std::expected<int, std::string> get(const std::string&                                url,
                                      std::optional<std::pair<uint64_t, uint64_t>>      range,
                                      const std::function<bool(std::span<const char>)>& piece) override {
    if(!m_session)
      return std::unexpected(lastError("WinHttpOpen"));
    const std::wstring link = wide(url);
    URL_COMPONENTS     parts{.dwStructSize = sizeof(URL_COMPONENTS)};
    wchar_t            host[256] = {}, path[2048] = {};
    parts.lpszHostName     = host;
    parts.dwHostNameLength = DWORD(std::size(host));
    parts.lpszUrlPath      = path;
    parts.dwUrlPathLength  = DWORD(std::size(path));
    if(!WinHttpCrackUrl(link.c_str(), DWORD(link.size()), 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS)
      return std::unexpected(std::format("{}: not an https link", url));
    Handle connection(WinHttpConnect(m_session.h, host, parts.nPort, 0));
    if(!connection)
      return std::unexpected(lastError("WinHttpConnect"));
    Handle request(WinHttpOpenRequest(connection.h, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if(!request)
      return std::unexpected(lastError("WinHttpOpenRequest"));
    std::wstring headers;
    if(range)
      headers = wide(std::format("Range: bytes={}-{}\r\n", range->first, range->second - 1));
    if(!WinHttpSendRequest(request.h, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                           headers.empty() ? 0 : DWORD(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
       || !WinHttpReceiveResponse(request.h, nullptr))
      return std::unexpected(lastError("the request"));
    DWORD status = 0, size = sizeof(status);
    if(!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
      return std::unexpected(lastError("WinHttpQueryHeaders"));
    std::vector<char> buffer(kBlock);
    for(;;) {
      DWORD read = 0;
      if(!WinHttpReadData(request.h, buffer.data(), kBlock, &read))
        return std::unexpected(lastError("WinHttpReadData"));
      if(read == 0)
        break;
      if(!piece(std::span<const char>(buffer.data(), read)))
        break;
    }
    return int(status);
  }

private:
  Handle m_session;
};

}  // namespace

std::unique_ptr<KitTransport> httpTransport() {
  return std::make_unique<WinHttp>();
}

}  // namespace fv::plants
