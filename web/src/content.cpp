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
std::vector<PageFile> g_files;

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

// One response: a part of an open file -- a file of the pack, or one handed over (a range of it, when
// asked) -- bytes made here, or an error.
class Response : public CefResourceHandler {
public:
    Response(HANDLE file, unsigned long long offset, unsigned long long length, std::string bytes, int status, std::string mime)
        : file_(file), offset_(offset), length_(length), bytes_(std::move(bytes)), status_(status), mime_(std::move(mime)) {}
    Response(HANDLE pak, const webpak::Entry *entry, std::string bytes, int status, std::string mime)
        : Response(entry ? pak : nullptr, entry ? entry->offset : 0, entry ? entry->size : 0, std::move(bytes), status, std::move(mime)) {}

    bool Open(CefRefPtr<CefRequest> request, bool &handle, CefRefPtr<CefCallback>) override {
        handle = true;
        size_ = file_ ? (long long)length_ : (long long)bytes_.size();
        end_ = size_ - 1;
        if (status_ != 200) return true;
        // "Range: bytes=a-b", "bytes=a-" or "bytes=-n": 206 with that part, 416 when it is outside.
        const std::string range = request->GetHeaderByName("Range").ToString();
        if (range.rfind("bytes=", 0) != 0) return true;
        const std::string spec = range.substr(6);
        const size_t dash = spec.find('-');
        long long a = -1, b = -1;
        bool suffix = false;
        if (dash != std::string::npos && spec.find(',') == std::string::npos) {
            const std::string first = spec.substr(0, dash), second = spec.substr(dash + 1);
            if (first.empty() && !second.empty()) {
                a = std::max(0LL, size_ - atoll(second.c_str()));
                b = size_ - 1;
                suffix = true;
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
        first_ = a;
        end_ = b;
        // CEF itself skips to the start of a range that says where it starts, through Skip, before
        // it reads a byte (CefResourceHandler::Skip); reading starts at `a` here only for the last n
        // bytes, whose start only the size says. Starting there for the others too would put each
        // twice as far in, and fail any that starts past the middle of the file -- which is where a
        // media element reads an Ogg file's length before it plays a note of it.
        if (suffix) position_ = a;
        return true;
    }

    void GetResponseHeaders(CefRefPtr<CefResponse> response, int64_t &length, CefString &) override {
        CefResponse::HeaderMap h;
        h.insert({"Cache-Control", "no-store"});
        h.insert({"Access-Control-Allow-Origin", "*"});
        h.insert({"Accept-Ranges", "bytes"});
        if (status_ == 206)
            h.insert({"Content-Range", "bytes " + std::to_string(first_) + "-" + std::to_string(end_) + "/" + std::to_string(size_)});
        if (status_ == 416) h.insert({"Content-Range", "bytes */" + std::to_string(size_)});
        response->SetStatus(status_);
        response->SetStatusText(status_ == 200 ? "OK" : status_ == 206 ? "Partial Content" : status_ == 416 ? "Range Not Satisfiable"
                                                                                                         : "Not Found");
        response->SetHeaderMap(h);
        response->SetMimeType(mime_);
        length = status_ == 200 || status_ == 206 ? end_ - first_ + 1 : 0;
    }

    bool Read(void *out, int want, int &got, CefRefPtr<CefResourceReadCallback>) override {
        got = 0;
        if (status_ != 200 && status_ != 206) return false;
        const long long left = end_ - position_ + 1;
        if (left <= 0 || want <= 0) return false;
        const uint32_t n = (uint32_t)std::min<long long>(want, left);
        if (file_) {
            uint32_t read = 0;
            if (!webpak::ReadAt(file_, offset_ + (uint64_t)position_, out, n, &read) || !read) return false;
            got = (int)read;
        } else {
            memcpy(out, bytes_.data() + position_, n);
            got = (int)n;
        }
        position_ += got;
        return true;
    }

    // CEF's skip to the start of the range asked for (Open). Nothing is read of a part that is not
    // there, so CEF is told it has skipped what it asked for, and goes on to the 416 that says so.
    bool Skip(int64_t skip, int64_t &skipped, CefRefPtr<CefResourceSkipCallback>) override {
        if (status_ != 200 && status_ != 206) {
            skipped = std::max<int64_t>(skip, 0);
            return true;
        }
        skipped = std::clamp<long long>(skip, 0, end_ - position_ + 1);
        position_ += skipped;
        return true;
    }

    void Cancel() override {}

private:
    HANDLE file_;
    unsigned long long offset_, length_;
    std::string bytes_;
    int status_;
    std::string mime_;
    // The size of the whole; the first and the last byte of the part answered; the next byte to read.
    long long size_ = 0, first_ = 0, end_ = -1, position_ = 0;
    IMPLEMENT_REFCOUNTING(Response);
};

// A handed-over file, when `path` (decoded, without its leading '/') names one: animelogon-files/<name>.
CefRefPtr<CefResourceHandler> FileAt(const std::string &path) {
    if (path.rfind(kFiles, 0) != 0) return nullptr;
    const std::string name = path.substr(sizeof(kFiles) - 1);
    for (const PageFile &f : g_files)
        if (f.name == name) return new Response(f.handle, 0, f.size, std::string(), 200, MimeOf(name));
    return new Response(nullptr, nullptr, std::string(), 404, "text/plain");
}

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
        if (CefRefPtr<CefResourceHandler> file = FileAt(path)) return file;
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

class Local : public CefSchemeHandlerFactory {
public:
    CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString &,
                                         CefRefPtr<CefRequest> request) override {
        CefURLParts parts;
        CefParseURL(request->GetURL(), parts);
        std::string path = CefURIDecode(CefString(&parts.path), true, cef_uri_unescape_rule_t(UU_SPACES | UU_URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS))
                               .ToString();
        while (!path.empty() && path[0] == '/') path.erase(0, 1);
        if (CefRefPtr<CefResourceHandler> file = FileAt(path)) return file;
        return new Response(nullptr, nullptr, std::string(), 404, "text/plain");
    }

private:
    IMPLEMENT_REFCOUNTING(Local);
};

// `text` with each @NAME@ in it (capital letters) that `values` names replaced, in one pass: what a
// value says is never looked at again, so a value that holds "@TOKEN@" stays as it is.
std::string Fill(const std::string &text, const std::vector<std::pair<std::string, std::string>> &values) {
    std::string out;
    size_t at = 0;
    for (;;) {
        const size_t open = text.find('@', at);
        const size_t close = open == std::string::npos ? std::string::npos : text.find('@', open + 1);
        if (close == std::string::npos) break;
        const std::string name = text.substr(open + 1, close - open - 1);
        const auto known = std::find_if(values.begin(), values.end(), [&](const auto &v) { return v.first == name; });
        if (known == values.end()) {
            out.append(text, at, open + 1 - at);
            at = open + 1;
            continue;
        }
        out.append(text, at, open - at);
        out += known->second;
        at = close + 1;
    }
    out.append(text, at, std::string::npos);
    return out;
}

// What a page stored as the JSON object of strings it is given back as, whatever `stored` holds:
// anything but a string is left out, and anything else than an object is an empty one.
std::string StoredObject(const std::string &stored) {
    CefRefPtr<CefDictionaryValue> kept = CefDictionaryValue::Create();
    CefRefPtr<CefValue> v = CefParseJSON(stored, JSON_PARSER_RFC);
    if (v && v->GetType() == VTYPE_DICTIONARY) {
        CefRefPtr<CefDictionaryValue> d = v->GetDictionary();
        CefDictionaryValue::KeyList keys;
        d->GetKeys(keys);
        for (const CefString &key : keys)
            if (d->GetType(key) == VTYPE_STRING) kept->SetString(key, d->GetString(key));
    }
    CefRefPtr<CefValue> out = CefValue::Create();
    out->SetDictionary(kept);
    return CefWriteJSON(out, JSON_WRITER_DEFAULT).ToString();
}

}  // namespace

bool IsPageFileName(const std::string &name) {
    const size_t dot = name.find('.');
    if (dot != 64 || name.size() < 67 || name.size() > 69) return false;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (i == 64) continue;
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (i > 64 && c >= 'a' && c <= 'z'))) return false;
    }
    return true;
}

bool Ready(HANDLE pak) {
    std::wstring why;
    return webpak::ReadIndex(pak, &g_index, &why);
}

CefRefPtr<CefSchemeHandlerFactory> Content(HANDLE pak, const std::string &page, const std::string &script,
                                           const std::vector<PageFile> &files) {
    g_files = files;
    return new Factory(pak, page, script);
}

CefRefPtr<CefSchemeHandlerFactory> LocalFiles(const std::vector<PageFile> &files) {
    g_files = files;
    return new Local();
}

std::string Shim(const std::string &properties, const std::string &token, int fps, const std::string &language,
                 const std::string &storage) {
    // The properties as JSON again, so that what goes into the page is only ever a JSON object;
    // "</" written as "<\/" so that no value can end the script element.
    CefRefPtr<CefValue> v = CefParseJSON(properties, JSON_PARSER_RFC);
    std::string json = v && v->GetType() == VTYPE_DICTIONARY ? CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString() : "{}";
    for (size_t at = 0; (at = json.find("</", at)) != std::string::npos; at += 3) json.replace(at, 2, "<\\/");
    // What the page stored, which the page wrote and so may be anything: every "<" in it written as
    // "<", which JSON reads the same and leaves the script element no tag to find.
    std::string stored = StoredObject(storage);
    for (size_t at = 0; (at = stored.find('<', at)) != std::string::npos; at += 6) stored.replace(at, 1, "\\u003c");
    CefRefPtr<CefValue> t = CefValue::Create();
    t->SetString(token);
    CefRefPtr<CefValue> l = CefValue::Create();
    l->SetString(language);
    return Fill(kShim, {{"PROPERTIES", json},
                        {"TOKEN", CefWriteJSON(t, JSON_WRITER_DEFAULT).ToString()},
                        {"FPS", std::to_string(fps)},
                        {"LANGUAGE", CefWriteJSON(l, JSON_WRITER_DEFAULT).ToString()},
                        {"STORAGE", stored}});
}

}  // namespace animelogon::web
