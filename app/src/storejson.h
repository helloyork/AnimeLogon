// A component's store values (animelogon/componentdata.h) as JSON and back: what the settings app's
// Feed page reads and writes, and what tools take on their command lines. A JSON array is a list, an
// object a table; null has no store value.
#pragma once

#include <memory>
#include <utility>

#include "animelogon/expr.h"
#include "json.h"

namespace app {

inline void WriteStoreValue(json::Writer &w, const animelogon::expr::Value &v) {
    using animelogon::expr::Value;
    switch (v.type()) {
    case Value::Type::Boolean: w.Bool(v.boolean()); break;
    case Value::Type::Number: w.Number(v.number()); break;
    case Value::Type::String: w.String(v.string()); break;
    case Value::Type::Table: {
        const animelogon::expr::Table &t = *v.table();
        if (!t.fields.empty()) {
            w.BeginObject();
            for (const auto &[key, item] : t.fields) {
                w.Key(key);
                WriteStoreValue(w, item);
            }
            w.EndObject();
        } else {
            w.BeginArray();
            for (const Value &item : t.list) WriteStoreValue(w, item);
            w.EndArray();
        }
        break;
    }
    default: w.Null(); break;
    }
}

// False for null anywhere in `j`.
inline bool StoreValueOf(const json::Value &j, animelogon::expr::Value *out) {
    using animelogon::expr::Table;
    using animelogon::expr::Value;
    switch (j.type()) {
    case json::Value::Type::Bool: *out = Value::Boolean(j.Bool()); return true;
    case json::Value::Type::Number: *out = Value::Number(j.Num()); return true;
    case json::Value::Type::String: *out = Value::String(j.Str()); return true;
    case json::Value::Type::Array: {
        Table t;
        for (const json::Value &item : j.Items()) {
            Value v;
            if (!StoreValueOf(item, &v)) return false;
            t.list.push_back(std::move(v));
        }
        *out = Value::Of(std::make_shared<const Table>(std::move(t)));
        return true;
    }
    case json::Value::Type::Object: {
        Table t;
        for (const auto &[key, item] : j.Members()) {
            Value v;
            if (!StoreValueOf(item, &v)) return false;
            t.fields.emplace(key, std::move(v));
        }
        *out = Value::Of(std::make_shared<const Table>(std::move(t)));
        return true;
    }
    default: return false;
    }
}

}  // namespace app
