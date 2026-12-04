#include "output.h"

namespace animelogon::checker {

std::wstring Where(const Diagnostic &d) {
    if (d.file.empty()) return L"";
    if (d.line > 0) return d.file + L":" + std::to_wstring(d.line);
    if (d.file == L"component.alc" || d.file == L"theme.xml" || d.message.compare(0, d.file.size(), d.file) == 0) return L"";
    return d.file;
}

std::vector<std::wstring> Lines(const Result &r, bool withOk) {
    std::vector<std::wstring> lines;
    for (const Diagnostic &d : r.report.items()) {
        const std::wstring where = Where(d);
        lines.push_back(r.path + L": " + (where.empty() ? L"" : where + L": ") + SeverityName(d.severity) + L": " + d.message);
    }
    if (withOk && r.ok()) lines.push_back(r.path + L": ok" + (r.summary.empty() ? L"" : L", " + r.summary));
    return lines;
}

namespace {

void StringOrNull(json::Writer *w, std::wstring_view key, const std::wstring &value) {
    if (value.empty()) w->Key(key).Null();
    else w->Member(key, value);
}

}  // namespace

void WriteResult(json::Writer *w, const Result &r) {
    w->BeginObject().Member(L"path", r.path).Member(L"kind", KindName(r.kind));
    if (r.format) w->Member(L"format", r.format);
    else w->Key(L"format").Null();
    w->Member(L"ok", r.ok());
    w->Key(L"diagnostics").BeginArray();
    for (const Diagnostic &d : r.report.items()) {
        w->BeginObject().Member(L"severity", SeverityName(d.severity));
        StringOrNull(w, L"file", d.file);
        if (d.line > 0) w->Member(L"line", d.line);
        else w->Key(L"line").Null();
        // The column is known where component.alc does not read; the other readers know a line only.
        // A stable id for each kind of refusal is reserved: it comes as a value of "code".
        if (d.column > 0) w->Member(L"column", d.column);
        else w->Key(L"column").Null();
        w->Member(L"message", d.message);
        w->Key(L"code").Null();
        w->EndObject();
    }
    w->EndArray();
    StringOrNull(w, L"summary", r.summary);
    w->EndObject();
}

}  // namespace animelogon::checker
