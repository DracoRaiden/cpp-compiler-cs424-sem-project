#pragma once

// Lightweight, header-only streaming JSON serializer for PrismCC++.
// Used across all phases to export diagnostics, tokens, ASTs, IR, CFGs,
// and optimization telemetry without external JSON dependencies.

#include <sstream>
#include <string>
#include <vector>

namespace prismcc {

// Escapes quotes, backslashes, and ASCII control bytes (< 0x20) for JSON strings.
inline std::string jsonEscape(const std::string& s) {
    std::ostringstream oss;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        switch (c) {
            case '"':  oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b";  break;
            case '\f': oss << "\\f";  break;
            case '\n': oss << "\\n";  break;
            case '\r': oss << "\\r";  break;
            case '\t': oss << "\\t";  break;
            default:
                if (c < 0x20) {
                    const char* hex = "0123456789abcdef";
                    oss << "\\u00" << hex[(c >> 4) & 0xF] << hex[c & 0xF];
                } else {
                    oss << static_cast<char>(c);
                }
                break;
        }
    }
    return oss.str();
}

// Returns s escaped and wrapped in double quotes as a JSON string literal.
inline std::string jsonStr(const std::string& s) {
    return "\"" + jsonEscape(s) + "\"";
}

// Stateful streaming JSON builder supporting compact or 2-space-indented output.
// Tracks open container frames (stack_), whether each container already holds an
// element (has_elements), and whether a key was just written (just_wrote_key_) so
// callers do not have to manage separating commas or indentation manually.
class JsonWriter {
public:
    explicit JsonWriter(bool pretty = true) : pretty_(pretty) {}

    void beginObject() {
        maybeComma();
        oss_ << "{";
        stack_.push_back({true, false});
    }

    void endObject() {
        bool empty = stack_.back().has_elements == false;
        stack_.pop_back();
        if (pretty_ && !empty) {
            oss_ << "\n" << indent();
        }
        oss_ << "}";
        markElementWritten();
    }

    void beginArray() {
        maybeComma();
        oss_ << "[";
        stack_.push_back({false, false});
    }

    void endArray() {
        bool empty = stack_.back().has_elements == false;
        stack_.pop_back();
        if (pretty_ && !empty) {
            oss_ << "\n" << indent();
        }
        oss_ << "]";
        markElementWritten();
    }

    void key(const std::string& k) {
        maybeComma();
        oss_ << jsonStr(k) << (pretty_ ? ": " : ":");
        just_wrote_key_ = true;
    }

    void value(const std::string& v) {
        maybeComma();
        oss_ << jsonStr(v);
        markElementWritten();
    }

    void value(const char* v) {
        value(std::string(v ? v : ""));
    }

    void value(long long v) {
        maybeComma();
        oss_ << v;
        markElementWritten();
    }

    void value(int v) {
        value(static_cast<long long>(v));
    }

    void value(size_t v) {
        maybeComma();
        oss_ << v;
        markElementWritten();
    }

    void value(double v) {
        maybeComma();
        std::ostringstream tmp;
        tmp << v;
        std::string s = tmp.str();
        // Standard JSON forbids NaN/Infinity; clamp non-finite values to 0.
        if (s == "nan" || s == "-nan" || s == "inf" || s == "-inf") {
            oss_ << "0";
        } else {
            oss_ << s;
        }
        markElementWritten();
    }

    void value(bool v) {
        maybeComma();
        oss_ << (v ? "true" : "false");
        markElementWritten();
    }

    void nullValue() {
        maybeComma();
        oss_ << "null";
        markElementWritten();
    }

    // Convenience helpers emitting a "key": value pair inside an open object.
    void kv(const std::string& k, const std::string& v) { key(k); value(v); }
    void kv(const std::string& k, const char* v) { key(k); value(v); }
    void kv(const std::string& k, long long v) { key(k); value(v); }
    void kv(const std::string& k, int v) { key(k); value(v); }
    void kv(const std::string& k, size_t v) { key(k); value(v); }
    void kv(const std::string& k, double v) { key(k); value(v); }
    void kv(const std::string& k, bool v) { key(k); value(v); }

    std::string str() const { return oss_.str(); }

private:
    // Nesting state for an open JSON object or array.
    struct Frame {
        bool is_object;
        bool has_elements;
    };

    std::ostringstream oss_;
    bool pretty_;
    bool just_wrote_key_ = false;
    std::vector<Frame> stack_;

    std::string indent() const {
        return std::string(stack_.size() * 2, ' ');
    }

    // Emits a comma and indentation before a new element or key, skipping both
    // right after key() so the value is placed directly after ": ".
    void maybeComma() {
        if (just_wrote_key_) {
            just_wrote_key_ = false;
            return;
        }
        if (!stack_.empty()) {
            if (stack_.back().has_elements) {
                oss_ << ",";
            }
            if (pretty_) {
                oss_ << "\n" << indent();
            }
        }
    }

    // Marks the enclosing container non-empty so subsequent entries get a comma.
    void markElementWritten() {
        just_wrote_key_ = false;
        if (!stack_.empty()) {
            stack_.back().has_elements = true;
        }
    }
};

}  // namespace prismcc
