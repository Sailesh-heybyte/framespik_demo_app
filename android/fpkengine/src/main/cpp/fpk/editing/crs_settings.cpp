#include "crs_settings.h"

#include <algorithm>
#include <cmath>
#include <regex>

#include "npy.h"

namespace fpk::edit {

double crsAmount(const std::string &text) {
    try {
        std::string body = text;
        body.erase(std::remove(body.begin(), body.end(), '+'), body.end());
        size_t used = 0;
        const double number = std::stod(body, &used);
        if (!used || !std::isfinite(number)) return 0;
        return number;
    } catch (...) {
        return 0;
    }
}

std::map<std::string, std::string> crsAttributes(const std::string &tag) {
    std::map<std::string, std::string> found;
    static const std::regex re("crs:([A-Za-z][A-Za-z0-9_]*)\\s*=\\s*\"([^\"]*)\"");
    for (auto it = std::sregex_iterator(tag.begin(), tag.end(), re); it != std::sregex_iterator(); ++it) {
        std::string value = (*it)[2].str();
        value = std::regex_replace(value, std::regex("&amp;"), "&");
        value = std::regex_replace(value, std::regex("&lt;"), "<");
        value = std::regex_replace(value, std::regex("&gt;"), ">");
        value = std::regex_replace(value, std::regex("&quot;"), "\"");
        found[(*it)[1].str()] = value;
    }
    return found;
}

std::string crsDescriptionTag(const std::string &content) {
    static const std::regex re("<rdf:Description\\b[^>]*>", std::regex::icase);
    std::smatch match;
    if (!std::regex_search(content, match, re)) return {};
    return match.str();
}

std::map<std::string, std::vector<std::pair<int, int>>> curvePairs(const std::string &body) {
    std::map<std::string, std::vector<std::pair<int, int>>> found;
    for (int i = 0; i < 4; ++i) {
        const std::regex element("<crs:" + std::string(kCurveCrs[i]) + ">\\s*<rdf:Seq>([\\s\\S]*?)</rdf:Seq>", std::regex::icase);
        std::smatch match;
        if (!std::regex_search(body, match, element)) continue;
        const std::regex pair("<rdf:li>\\s*(-?\\d+(?:\\.\\d+)?)\\s*,\\s*(-?\\d+(?:\\.\\d+)?)\\s*</rdf:li>");
        std::vector<std::pair<int, int>> points;
        const std::string chunk = match[1].str();
        for (auto it = std::sregex_iterator(chunk.begin(), chunk.end(), pair); it != std::sregex_iterator(); ++it)
            points.emplace_back(static_cast<int>(fpk::npy::pyRoundInt(std::stod((*it)[1].str()))),
                                static_cast<int>(fpk::npy::pyRoundInt(std::stod((*it)[2].str()))));
        if (!points.empty()) found[kCurveKeys[i]] = std::move(points);
    }
    return found;
}

fpk::editjson::Json panelFromFields(const std::map<std::string, std::string> &found,
                                    const std::map<std::string, std::vector<std::pair<int, int>>> &curves) {
    using fpk::editjson::Json;
    Json edit;
    edit.type = Json::Type::Object;
    auto putNum = [&](const std::string &key, double value) {
        Json n;
        n.type = Json::Type::Number;
        n.n = value;
        edit.o.emplace_back(key, std::move(n));
    };
    auto putBool = [&](const std::string &key, bool value) {
        Json n;
        n.type = Json::Type::Bool;
        n.b = value;
        edit.o.emplace_back(key, std::move(n));
    };
    if (found.count("Exposure2012")) {
        const double stops = fpk::npy::pyRound(crsAmount(found.at("Exposure2012")), 2);
        putNum("exposure", fpk::npy::pyRound(stops * 20.0, 2));
    }
    for (const FieldName &field : kSliderFields)
        if (found.count(field.crs)) putNum(field.panel, static_cast<double>(fpk::npy::pyRoundInt(crsAmount(found.at(field.crs)))));
    Json hsl;
    hsl.type = Json::Type::Object;
    for (int i = 0; i < 8; ++i) {
        const std::string hue = "HueAdjustment" + std::string(kHslCrs[i]);
        const std::string sat = "SaturationAdjustment" + std::string(kHslCrs[i]);
        const std::string lum = "LuminanceAdjustment" + std::string(kHslCrs[i]);
        if (!found.count(hue) && !found.count(sat) && !found.count(lum)) continue;
        const int h = static_cast<int>(fpk::npy::pyRoundInt(crsAmount(found.count(hue) ? found.at(hue) : "0")));
        const int s = static_cast<int>(fpk::npy::pyRoundInt(crsAmount(found.count(sat) ? found.at(sat) : "0")));
        const int l = static_cast<int>(fpk::npy::pyRoundInt(crsAmount(found.count(lum) ? found.at(lum) : "0")));
        if (!h && !s && !l) continue;
        Json row;
        row.type = Json::Type::Object;
        auto cell = [](double v) {
            Json n;
            n.type = Json::Type::Number;
            n.n = v;
            return n;
        };
        row.o = {{"hue", cell(h)}, {"saturation", cell(s)}, {"luminance", cell(l)}};
        hsl.o.emplace_back(kHslKeys[i], std::move(row));
    }
    if (!hsl.o.empty()) edit.o.emplace_back("hsl", std::move(hsl));
    if (found.count("ConvertToGrayscale") && found.at("ConvertToGrayscale") == "True") putBool("monochrome", true);
    Json parsedCurves;
    parsedCurves.type = Json::Type::Object;
    for (const auto &curve : curves) {
        Json points;
        points.type = Json::Type::Array;
        for (const auto &pair : curve.second) {
            const double x = std::max(0.0, std::min(1.0, pair.first / 255.0));
            const double y = std::max(0.0, std::min(1.0, pair.second / 255.0));
            Json point;
            point.type = Json::Type::Array;
            Json nx;
            nx.type = Json::Type::Number;
            nx.n = fpk::npy::pyRound(x, 4);
            Json ny = nx;
            ny.n = fpk::npy::pyRound(y, 4);
            point.a = {nx, ny};
            points.a.push_back(point);
        }
        if (points.a.size() >= 2) parsedCurves.o.emplace_back(curve.first, std::move(points));
    }
    if (!parsedCurves.o.empty()) edit.o.emplace_back("curves", std::move(parsedCurves));
    return edit;
}

PacketParts readPacket(const std::string &content) {
    PacketParts parts;
    const std::string tag = crsDescriptionTag(content);
    if (tag.empty()) return parts;
    parts.fields = crsAttributes(tag);
    const auto end = content.find(tag);
    const std::string body = end == std::string::npos ? std::string() : content.substr(end + tag.size());
    static const std::regex lookRe("<crs:Look\\b[\\s\\S]*?</crs:Look>", std::regex::icase);
    parts.curves = curvePairs(std::regex_replace(body, lookRe, ""));
    parts.look.type = fpk::editjson::Json::Type::Object;
    return parts;
}

}  // namespace fpk::edit
