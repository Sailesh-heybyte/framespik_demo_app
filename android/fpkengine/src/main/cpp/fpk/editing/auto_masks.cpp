#include "auto_masks.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>

#if __has_include("pyjson.h")
#include "pyjson.h"
#else
#include "pending/pyjson_api.h"
#endif

namespace fpk::edit {

namespace {

std::int64_t areaOf(const SubjectBox &box) {
    return static_cast<std::int64_t>(box.w) * static_cast<std::int64_t>(box.h);
}

}  // namespace

std::vector<SubjectMask> subjectMasks(const std::vector<SubjectBox> &boxes, std::pair<int, int> shape,
                                      const SceneReading &reading, std::optional<double> faceLight,
                                      const cv::Mat *rendered, const fpk::editjson::Json *personBox) {
    // del rendered, person_box. The pair is the face ellipse. Region masks are separate.
    (void)rendered;
    (void)personBox;
    if (boxes.empty()) return {};

    const int height = shape.first;
    const int width = shape.second;

    std::int64_t largest = 0;
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const std::int64_t area = areaOf(boxes[i]);
        if (i == 0 || area > largest) largest = area;
    }
    std::vector<SubjectBox> main;
    main.reserve(boxes.size());
    for (const SubjectBox &box : boxes) {
        // int >= float: the product becomes a double, then compares with largest * 0.35.
        if (static_cast<double>(areaOf(box)) >= static_cast<double>(largest) * 0.35) main.push_back(box);
    }
    if (main.empty()) throw std::runtime_error("ValueError: min() iterable argument is empty");

    double leftEdge = 0;
    for (std::size_t i = 0; i < main.size(); ++i) {
        const double grown = 1.3 * static_cast<double>(main[i].w);
        const double edge = static_cast<double>(main[i].x) - grown;
        if (i == 0 || edge < leftEdge) leftEdge = edge;
    }
    double rightEdge = 0;
    for (std::size_t i = 0; i < main.size(); ++i) {
        const double grown = 2.3 * static_cast<double>(main[i].w);
        const double edge = static_cast<double>(main[i].x) + grown;
        if (i == 0 || edge > rightEdge) rightEdge = edge;
    }
    double topEdge = 0;
    for (std::size_t i = 0; i < main.size(); ++i) {
        const double grown = 0.9 * static_cast<double>(main[i].h);
        const double edge = static_cast<double>(main[i].y) - grown;
        if (i == 0 || edge < topEdge) topEdge = edge;
    }
    double bottomEdge = 0;
    for (std::size_t i = 0; i < main.size(); ++i) {
        const double grown = 6.5 * static_cast<double>(main[i].h);
        const double edge = static_cast<double>(main[i].y) + grown;
        if (i == 0 || edge > bottomEdge) bottomEdge = edge;
    }

    if (width == 0) throw std::runtime_error("ZeroDivisionError: float division by zero");
    double left = leftEdge / static_cast<double>(width);
    double right = rightEdge / static_cast<double>(width);
    if (height == 0) throw std::runtime_error("ZeroDivisionError: float division by zero");
    double top = topEdge / static_cast<double>(height);
    double bottom = bottomEdge / static_cast<double>(height);

    left = std::max(-0.25, left);
    right = std::min(1.25, right);
    top = std::max(-0.25, top);
    bottom = std::min(1.35, bottom);
    if (right - left < 0.12 || bottom - top < 0.12) return {};

    const double spanX = std::max(0.0, std::min(1.0, right) - std::max(0.0, left));
    const double spanY = std::max(0.0, std::min(1.0, bottom) - std::max(0.0, top));
    const double cover = spanX * spanY;
    const bool gentle = reading.light == "stage" || cover > 0.7;
    double lift = gentle ? 0.12 : 0.22;
    if (faceLight.has_value() && *faceLight < 0.16) lift = lift + 0.1;
    const double drop = gentle ? -0.15 : -0.32;

    SubjectMask subject;
    subject.name = "Subject";
    subject.kind = "subject";
    subject.left = pyRound(left, 4);
    subject.top = pyRound(top, 4);
    subject.right = pyRound(right, 4);
    subject.bottom = pyRound(bottom, 4);
    subject.feather = 70;
    subject.inverted = false;
    subject.exposure = pyRound(lift, 2);
    subject.saturation = 0;
    subject.warmth = reading.light == "stage" ? 0 : 3;

    SubjectMask background = subject;
    background.name = "Background";
    background.inverted = true;
    background.exposure = drop;
    background.saturation = reading.light == "stage" ? 0 : -8;
    background.warmth = 0;

    return {subject, background};
}

}  // namespace fpk::edit
