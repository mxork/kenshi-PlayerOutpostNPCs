// The log format, with no game headers so the checker can be tested natively.
//
// One line per event:   PON {"e":"<event>",...,"n":<sequence>,"t":<ms>}
// TESTING.md lists the events.
#pragma once

#include <cstdio>
#include <string>

inline std::string jsonString(const std::string& in)
{
    std::string out = "\"";
    for (size_t i = 0; i < in.size(); ++i)
    {
        unsigned char c = static_cast<unsigned char>(in[i]);
        if (c == '"' || c == '\\')
        {
            out += '\\';
            out += static_cast<char>(c);
        }
        else if (c < 0x20)
        {
            char buf[8];
            std::sprintf(buf, "\\u%04x", c);
            out += buf;
        }
        else
            out += static_cast<char>(c);
    }
    return out + "\"";
}

class LogLine
{
public:
    explicit LogLine(const char* event) : body_("\"e\":" + jsonString(event)) {}

    LogLine& i(const char* key, long value)
    {
        char buf[32];
        std::sprintf(buf, "%ld", value);
        return raw(key, buf);
    }

    LogLine& f(const char* key, double value)
    {
        // JSON has no infinity or NaN
        if (!(value == value) || value > 1e30 || value < -1e30)
            return raw(key, "null");
        char buf[48];
        std::sprintf(buf, "%.3f", value);
        return raw(key, buf);
    }

    LogLine& b(const char* key, bool value) { return raw(key, value ? "true" : "false"); }

    LogLine& s(const char* key, const std::string& value)
    {
        return raw(key, jsonString(value).c_str());
    }

    LogLine& ints(const char* key, const int* values, int count)
    {
        std::string list = "[";
        for (int n = 0; n < count; ++n)
        {
            char buf[32];
            std::sprintf(buf, "%s%d", n ? "," : "", values[n]);
            list += buf;
        }
        return raw(key, (list + "]").c_str());
    }

    const std::string& body() const { return body_; }

    std::string str(long sequence, long timeMs) const
    {
        char buf[64];
        std::sprintf(buf, ",\"n\":%ld,\"t\":%ld}", sequence, timeMs);
        return "PON {" + body_ + buf;
    }

private:
    std::string body_;

    LogLine& raw(const char* key, const char* value)
    {
        body_ += "," + jsonString(key) + ":" + value;
        return *this;
    }
};
