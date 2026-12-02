#include "content.h"

#include <algorithm>
#include <cstring>

#include "include/cef_parser.h"
#include "include/cef_resource_handler.h"
#include "include/wrapper/cef_helpers.h"

#include "animelogon/webpak.h"

namespace animelogon::web {
namespace {

// shim.js, as the build embeds it (web/CMakeLists.txt).
#include "shim.inc"

webpak::Index g_index;

constexpr uint64_t kMaxPageBytes = 32ull << 20;  // the page the script goes into is read whole

std::string MimeOf(const std::string &path) {
    const size_t dot = path.find_last_of('.');
    std::string ext = dot == std::string::npos ? "" : path.substr(dot + 1);
    for (char &c : ext) c = (char)tolower((unsigned char)c);
    // What Chromium needs exactly and its own table may not say.
    if (ext == "js" || ext == "mjs") return "text/javascript";
    if (ext == "json") return "application/json";
    if (ext == "wasm") return "application/wasm";
    if (ext == "html" || ext == "htm") return "text/html";
    if (ext == "css") return "text/css";
    if (ext == "svg") return "image/svg+xml";
    const std::string mime = ext.empty() ? "" : CefGetMimeType(ext).ToString();
    return mime.empty() ? "application/octet-stream" : mime;
}

// One response: a file of the pack (a range of it, when asked), bytes made here, or an error.
class Response : public CefResourceHandler {
public:
    Response(HANDLE pak, const webpak::Entry *entry, std::string bytes, int status, std::string mime)
        : pak_(pak), entry_(entry), bytes_(std::move(bytes)), status_(status), mime_(std::move(mime)) {}

    bool Open(CefRefPtr<CefRequest> request, bool &handle, CefRefPtr<CefCallback>) override {
        handle = true;
        size_ = entry_ ? (long long)entry_->size : (long long)bytes_.size();
        end_ = size_ - 1;
        if (status_ != 200) return true;
        // "Range: bytes=a-b", "bytes=a-" or "bytes=-n": 206 with that part, 416 when it is outside.
        const std::string range = request->GetHeaderByName("Range").ToString();
        if (range.rfind("bytes=", 0) != 0) return true;
        const std::string spec = range.substr(6);
        const size_t dash = spec.find('-');
        long long a = -1, b = -1;
        if (dash != std::string::npos && spec.find(',') == std::string::npos) {
            const std::string first = spec.substr(0, dash), second = spec.substr(dash + 1);
            if (first.empty() && !second.empty()) {
                a = std::max(0LL, size_ - atoll(second.c_str()));
                b = size_ - 1;
            } else if (!first.empty()) {
                a = atoll(first.c_str());
                b = second.empty() ? size_ - 1 : std::min(atoll(second.c_str()), size_ - 1);
            }
        }
        if (a < 0 || a > b || a >= size_) {
            status_ = 416;
            return true;
        }
        status_ = 206;
        position_ = a;
        end_ = b;
        return true;
    }

    void GetResponseHeaders(CefRefPtr<CefResponse> response, int64_t &length, CefString &) override {
        CefResponse::HeaderMap h;
        h.insert({"Cache-Control", "no-store"});
        h.insert({"Access-Control-Allow-Origin", "*"});
        h.insert({"Accept-Ranges", "bytes"});
        if (status_ == 206)
            h.insert({"Content-Range", "bytes " + std::to_string(position_) + "-" + std::to_string(end_) + "/" + std::to_string(size_)});
        if (status_ == 416) h.insert({"Content-Range", "bytes */" + std::to_string(size_)});
        response->SetStatus(status_);
        response->SetStatusText(status_ == 200 ? "OK" : status_ == 206 ? "Partial Content" : status_ == 416 ? "Range Not Satisfiable"
                                                                                                         : "Not Found");
        response->SetHeaderMap(h);
        response->SetMimeType(mime_);
        length = status_ == 200 || status_ == 206 ? end_ - position_ + 1 : 0;
    }

    bool Read(void *out, int want, int &got, CefRefPtr<CefResourceReadCallback>) override {
        got = 0;
        if (status_ != 200 && status_ != 206) return false;
        const long long left = end_ - position_ + 1;
        if (left <= 0 || want <= 0) return false;
        const uint32_t n = (uint32_t)std::min<long long>(want, left);
        if (entry_) {
            uint32_t read = 0;
            if (!webpak::ReadAt(pak_, entry_->offset + (uint64_t)position_, out, n, &read) || !read) return false;
            got = (int)read;
        } else {
            memcpy(out, bytes_.data() + position_, n);
            got = (int)n;
        }
        position_ += got;
        return true;
    }

    bool Skip(int64_t skip, int64_t &skipped, CefRefPtr<CefResourceSkipCallback>) override {
        skipped = std::min<long long>(skip, end_ - position_ + 1);
        position_ += skipped;
        return skipped > 0;
    }

    void Cancel() override {}

private:
    HANDLE pak_;
    const webpak::Entry *entry_;
    std::string bytes_;
    int status_;
    std::string mime_;
    long long size_ = 0, position_ = 0, end_ = -1;
    IMPLEMENT_REFCOUNTING(Response);
};

class Factory : public CefSchemeHandlerFactory {
public:
    Factory(HANDLE pak, std::string page, std::string script) : pak_(pak), page_(std::move(page)), script_(std::move(script)) {}

    CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString &,
                                         CefRefPtr<CefRequest> request) override {
        CefURLParts parts;
        CefParseURL(request->GetURL(), parts);
        std::string path =
            CefURIDecode(CefString(&parts.path), true,
                         cef_uri_unescape_rule_t(UU_SPACES | UU_PATH_SEPARATORS | UU_URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS))
                .ToString();
        while (!path.empty() && path[0] == '/') path.erase(0, 1);
        const webpak::Entry *entry = webpak::Find(g_index, path);
        if (!entry) return new Response(nullptr, nullptr, std::string(), 404, "text/plain");
        if (webpak::Key(path) != webpak::Key(page_) || entry->size > kMaxPageBytes)
            return new Response(pak_, entry, std::string(), 200, MimeOf(path));
        // The page, with the script at the top of its <head> (or of the document, when it has none).
        std::string html((size_t)entry->size, '\0');
        uint32_t got = 0;
        if (!html.empty() && (!webpak::ReadAt(pak_, entry->offset, html.data(), (uint32_t)html.size(), &got) || got != html.size()))
            return new Response(nullptr, nullptr, std::string(), 404, "text/plain");
        std::string lower = html;
        for (char &c : lower) c = (char)tolower((unsigned char)c);
        const std::string tag = "<script>" + script_ + "</script>";
        const size_t head = lower.find("<head");
        const size_t close = head == std::string::npos ? std::string::npos : html.find('>', head);
        if (close != std::string::npos) html.insert(close + 1, tag);
        else html.insert(0, tag);
        return new Response(nullptr, nullptr, std::move(html), 200, "text/html");
    }

private:
    HANDLE pak_;
    std::string page_, script_;
    IMPLEMENT_REFCOUNTING(Factory);
};

void Replace(std::string *s, const std::string &what, const std::string &with) {
    const size_t at = s->find(what);
    if (at != std::string::npos) s->replace(at, what.size(), with);
}

}  // namespace

bool Ready(HANDLE pak) {
    std::wstring why;
    return webpak::ReadIndex(pak, &g_index, &why);
}

CefRefPtr<CefSchemeHandlerFactory> Content(HANDLE pak, const std::string &page, const std::string &script) {
    return new Factory(pak, page, script);
}

std::string Shim(const std::string &properties, const std::string &token, int fps) {
    // The properties as JSON again, so that what goes into the page is only ever a JSON object;
    // "</" written as "<\/" so that no value can end the script element.
    CefRefPtr<CefValue> v = CefParseJSON(properties, JSON_PARSER_RFC);
    std::string json = v && v->GetType() == VTYPE_DICTIONARY ? CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString() : "{}";
    for (size_t at = 0; (at = json.find("</", at)) != std::string::npos; at += 3) json.replace(at, 2, "<\\/");
    CefRefPtr<CefValue> t = CefValue::Create();
    t->SetString(token);
    std::string script = kShim;
    Replace(&script, "@PROPERTIES@", json);
    Replace(&script, "@TOKEN@", CefWriteJSON(t, JSON_WRITER_DEFAULT).ToString());
    Replace(&script, "@FPS@", std::to_string(fps));
    return script;
}

}  // namespace animelogon::web
