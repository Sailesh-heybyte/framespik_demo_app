// Calls that auto_values makes into units whose headers cannot share a
// translation unit with pending/auto_settings_api.h or with each other.
//
//   readSceneOf          auto_exposure.h  (its own SceneReading)
//   naturalRenderCheckOf auto_render.h    (its own WorkCopy)
//   evenParametricOf     auto_render.h
//   styleSuggestOf       style_memory.h   (styleLoad + styleSuggest)
// The pragma below is the only contract flag this file can set. CMakeLists.txt is not ours.
#pragma STDC FP_CONTRACT OFF

#include "auto_settings.h"

#include "auto_exposure.h"
#include "auto_render.h"
#include "pyjson.h"
#include "style_memory.h"

#include <optional>
#include <utility>

namespace fpk::edit {

namespace {

bool isObject(const fpk::editjson::Json &node) { return node.type == fpk::editjson::Json::Type::Object; }

}  // namespace

SceneView readSceneOf(const cv::Mat &rgb, const std::vector<std::array<int, 4>> &faces, bool hasIso, double iso) {
    std::optional<double> isoValue;
    if (hasIso) isoValue = iso;
    const SceneReading reading = readScene(rgb, faces, isoValue);
    SceneView view;
    view.scene = reading.scene;
    view.tags = reading.tags;
    view.faces = reading.faces;
    view.hasFaceLight = reading.faceLight.has_value();
    if (view.hasFaceLight) view.faceLight = *reading.faceLight;
    view.key = reading.key;
    view.hasIso = reading.iso.has_value();
    if (view.hasIso) view.iso = *reading.iso;
    view.light = reading.light;
    view.dominant = reading.dominant;
    return view;
}

RenderOut naturalRenderCheckOf(const cv::Mat &image, const fpk::editjson::Json &bias, const std::string &develop,
                               fpk::editjson::Json values, const fpk::editjson::Json &hsl,
                               const fpk::editjson::Json *parametric, const std::string &intent) {
    // auto_render.h WorkCopy. Empty masks are None; this call does not read them.
    WorkCopy work;
    work.image = image;
    work.bias = bias;
    work.develop = develop;
    std::optional<fpk::editjson::Json> param;
    if (parametric != nullptr) param = *parametric;
    const cv::Mat shown = naturalRenderCheck(work, values, hsl, param, intent);
    RenderOut out;
    out.values = std::move(values);
    out.shown = shown;
    if (param) out.parametric = std::move(*param);
    else out.parametric.type = fpk::editjson::Json::Type::Null;
    return out;
}

fpk::editjson::Json evenParametricOf(const fpk::editjson::Json *parametric) {
    std::optional<fpk::editjson::Json> param;
    if (parametric != nullptr) param = *parametric;
    std::optional<fpk::editjson::Json> even = evenParametric(std::move(param));
    if (!even) {
        fpk::editjson::Json none;
        none.type = fpk::editjson::Json::Type::Null;
        return none;
    }
    return std::move(*even);
}

fpk::editjson::Json styleSuggestOf(const std::string *root, const fpk::editjson::Json &features, const std::string &light,
                                   const std::string &skipId) {
    // suggest() loads the store itself. styleSuggest is the already-ported body;
    // styleLoad() here is style_memory.py:72, the same call suggest makes first.
    std::optional<std::string> folder;
    if (root != nullptr) folder = *root;
    const fpk::editjson::Json store = styleLoad(folder);
    if (!isObject(store)) {
        fpk::editjson::Json empty;
        empty.type = fpk::editjson::Json::Type::Object;
        return styleSuggest(empty, features, light, skipId);
    }
    return styleSuggest(store, features, light, skipId);
}

}  // namespace fpk::edit
