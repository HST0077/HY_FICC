#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace ficc {

struct Json {
  enum Type { Null, Bool, Number, String, Array, Object } type = Null;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Json> a;
  std::map<std::string, Json> o;

  Json() = default;
  Json(std::nullptr_t) {}
  Json(bool v) : type(Bool), b(v) {}
  Json(double v) : type(Number), n(v) {}
  Json(int v) : type(Number), n(v) {}
  Json(const char* v) : type(String), s(v) {}
  Json(std::string v) : type(String), s(std::move(v)) {}

  static Json array() { Json j; j.type = Array; return j; }
  static Json object() { Json j; j.type = Object; return j; }

  const Json& operator[](const std::string& k) const {
    if (type != Object) throw std::runtime_error("JSON 객체가 필요합니다: " + k);
    auto it = o.find(k);
    if (it == o.end()) throw std::runtime_error("필수 입력값이 없습니다: " + k);
    return it->second;
  }
  Json& operator[](const std::string& k) {
    if (type == Null) type = Object;
    if (type != Object) throw std::runtime_error("JSON 객체가 아닙니다.");
    return o[k];
  }
  const Json& operator[](size_t i) const {
    if (type != Array || i >= a.size()) throw std::runtime_error("JSON 배열 인덱스가 잘못되었습니다.");
    return a[i];
  }
  bool has(const std::string& k) const { return type == Object && o.count(k); }
  double num() const {
    if (type != Number || !std::isfinite(n)) throw std::runtime_error("유한한 숫자가 필요합니다.");
    return n;
  }
  std::string str() const {
    if (type != String) throw std::runtime_error("문자열이 필요합니다.");
    return s;
  }
  const std::vector<Json>& arr() const {
    if (type != Array) throw std::runtime_error("배열이 필요합니다.");
    return a;
  }
  double get(const std::string& k, double d) const { return has(k) ? (*this)[k].num() : d; }
  std::string getstr(const std::string& k, const std::string& d) const { return has(k) ? (*this)[k].str() : d; }
  void push(Json v) {
    if (type == Null) type = Array;
    a.push_back(std::move(v));
  }
  std::vector<double> nums() const {
    std::vector<double> r;
    for (const auto& x : arr()) r.push_back(x.num());
    return r;
  }

  static Json from(const std::vector<double>& v) {
    Json j = array();
    for (double x : v) j.push(Json(x));
    return j;
  }

  static std::string quote(const std::string& v) {
    std::string r = "\"";
    for (unsigned char c : v) {
      switch (c) {
        case '"': r += "\\\""; break;
        case '\\': r += "\\\\"; break;
        case '\n': r += "\\n"; break;
        case '\r': r += "\\r"; break;
        case '\t': r += "\\t"; break;
        default:
          if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", c);
            r += buf;
          } else r += static_cast<char>(c);
      }
    }
    return r + "\"";
  }

  void write(std::string& out) const {
    switch (type) {
      case Null: out += "null"; break;
      case Bool: out += b ? "true" : "false"; break;
      case Number: {
        if (!std::isfinite(n)) { out += "null"; break; }
        char buf[40];
        std::snprintf(buf, sizeof(buf), "%.12g", n);
        out += buf;
        break;
      }
      case String: out += quote(s); break;
      case Array:
        out += '[';
        for (size_t i = 0; i < a.size(); ++i) {
          if (i) out += ',';
          a[i].write(out);
        }
        out += ']';
        break;
      case Object: {
        out += '{';
        bool first = true;
        for (const auto& kv : o) {
          if (!first) out += ',';
          first = false;
          out += quote(kv.first);
          out += ':';
          kv.second.write(out);
        }
        out += '}';
        break;
      }
    }
  }
  std::string dump() const { std::string r; write(r); return r; }

  static Json parse(const std::string& text) {
    Parser p{text, 0};
    Json j = p.value(0);
    p.ws();
    if (p.i != text.size()) throw std::runtime_error("JSON 뒤에 불필요한 문자가 있습니다.");
    return j;
  }

 private:
  struct Parser {
    const std::string& t;
    size_t i;
    void ws() {
      while (i < t.size() && (t[i] == ' ' || t[i] == '\n' || t[i] == '\r' || t[i] == '\t')) ++i;
    }
    char peek() {
      ws();
      if (i >= t.size()) throw std::runtime_error("JSON 입력이 끝났습니다.");
      return t[i];
    }
    unsigned hex4() {
      if (i + 4 > t.size()) throw std::runtime_error("잘못된 Unicode 이스케이프입니다.");
      unsigned v = 0;
      for (int k = 0; k < 4; ++k) {
        char c = t[i++];
        v <<= 4;
        if (c >= '0' && c <= '9') v += c - '0';
        else if (c >= 'a' && c <= 'f') v += c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v += c - 'A' + 10;
        else throw std::runtime_error("잘못된 Unicode 이스케이프입니다.");
      }
      return v;
    }
    static void utf8(std::string& r, unsigned c) {
      if (c < 0x80) r += char(c);
      else if (c < 0x800) {
        r += char(0xc0 | (c >> 6));
        r += char(0x80 | (c & 63));
      } else if (c < 0x10000) {
        r += char(0xe0 | (c >> 12));
        r += char(0x80 | ((c >> 6) & 63));
        r += char(0x80 | (c & 63));
      } else {
        r += char(0xf0 | (c >> 18));
        r += char(0x80 | ((c >> 12) & 63));
        r += char(0x80 | ((c >> 6) & 63));
        r += char(0x80 | (c & 63));
      }
    }
    std::string string() {
      if (peek() != '"') throw std::runtime_error("JSON 문자열이 필요합니다.");
      ++i;
      std::string r;
      while (i < t.size()) {
        char c = t[i++];
        if (c == '"') return r;
        if (c == '\\') {
          if (i >= t.size()) break;
          char e = t[i++];
          switch (e) {
            case '"': r += '"'; break;
            case '\\': r += '\\'; break;
            case '/': r += '/'; break;
            case 'b': r += '\b'; break;
            case 'f': r += '\f'; break;
            case 'n': r += '\n'; break;
            case 'r': r += '\r'; break;
            case 't': r += '\t'; break;
            case 'u': {
              unsigned c1 = hex4();
              if (c1 >= 0xd800 && c1 <= 0xdbff) {
                if (i + 2 > t.size() || t[i] != '\\' || t[i + 1] != 'u')
                  throw std::runtime_error("잘못된 Unicode 서로게이트입니다.");
                i += 2;
                unsigned c2 = hex4();
                if (c2 < 0xdc00 || c2 > 0xdfff) throw std::runtime_error("잘못된 Unicode 서로게이트입니다.");
                c1 = 0x10000 + ((c1 - 0xd800) << 10) + (c2 - 0xdc00);
              }
              utf8(r, c1);
              break;
            }
            default: throw std::runtime_error("잘못된 JSON 이스케이프입니다.");
          }
        } else r += c;
      }
      throw std::runtime_error("JSON 문자열이 닫히지 않았습니다.");
    }
    Json value(int depth) {
      if (depth > 64) throw std::runtime_error("JSON 중첩이 너무 깊습니다.");
      char c = peek();
      if (c == '"') return Json(string());
      if (c == '{') {
        ++i;
        Json j = object();
        if (peek() == '}') { ++i; return j; }
        while (true) {
          std::string k = string();
          if (peek() != ':') throw std::runtime_error("JSON ':'가 필요합니다.");
          ++i;
          j.o[k] = value(depth + 1);
          if (peek() == '}') { ++i; return j; }
          if (peek() != ',') throw std::runtime_error("JSON ','가 필요합니다.");
          ++i;
        }
      }
      if (c == '[') {
        ++i;
        Json j = array();
        if (peek() == ']') { ++i; return j; }
        while (true) {
          j.push(value(depth + 1));
          if (peek() == ']') { ++i; return j; }
          if (peek() != ',') throw std::runtime_error("JSON ','가 필요합니다.");
          ++i;
        }
      }
      for (auto lit : {std::string("true"), std::string("false"), std::string("null")}) {
        if (t.compare(i, lit.size(), lit) == 0) {
          i += lit.size();
          if (lit == "null") return Json();
          return Json(lit == "true");
        }
      }
      if (c == '-' || (c >= '0' && c <= '9')) {
        const char* start = t.c_str() + i;
        char* end = nullptr;
        double v = std::strtod(start, &end);
        if (end == start || !std::isfinite(v)) throw std::runtime_error("잘못된 JSON 숫자입니다.");
        i += size_t(end - start);
        return Json(v);
      }
      throw std::runtime_error("잘못된 JSON 입력입니다.");
    }
  };
};

}  // namespace ficc
