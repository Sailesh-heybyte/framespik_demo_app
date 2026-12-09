// edit-auto_scene_notes: note_scene and warm_scene_maps.
//
//   fpk_probe edit-auto_scene_notes note <photo> <eventDir|->
//   fpk_probe edit-auto_scene_notes warm <eventDir|-> <photo>...
//
// "-" is Python None. note writes <eventDir>/auto-event.json and prints
// "returned 0" or "returned 1". The JSON file is the float contract
// (json.dumps / repr). warm prints one "faces N" block per photo, then
// "x y w h" lines, after the scene-map cache has been written.
#include "registry.h"

#include <array>
#include <cstring>
#include <exception>
#include <iostream>
#include <string>
#include <vector>

#include "auto_scene_notes.h"

namespace {

const std::string *hold(const char *text, std::string &storage) {
    if (std::strcmp(text, "-") == 0) return nullptr;
    storage = text;
    return &storage;
}

int usage() {
    std::cerr << "usage: edit-auto_scene_notes note <photo> <eventDir|->\n"
                 "       edit-auto_scene_notes warm <eventDir|-> <photo>...\n";
    return 2;
}

}  // namespace

int editAutoSceneNotes(int argc, char **argv) {
    try {
        if (argc < 3 || argv[2] == nullptr) return usage();
        if (std::strcmp(argv[2], "note") == 0) {
            if (argc != 5) return usage();
            std::string storage;
            const bool wrote = fpk::edit::noteScene(argv[3], hold(argv[4], storage));
            std::cout << "returned " << (wrote ? 1 : 0) << '\n';
            return 0;
        }
        if (std::strcmp(argv[2], "warm") == 0) {
            if (argc < 4) return usage();
            std::string storage;
            const std::string *eventDir = hold(argv[3], storage);
            std::vector<std::string> photos;
            for (int i = 4; i < argc; ++i) photos.emplace_back(argv[i]);
            fpk::edit::warmSceneMaps(photos, eventDir);
            for (const std::string &photo : photos) {
                const fpk::img::PilImage image = fpk::edit::startImage(photo);
                const std::vector<std::array<int, 4>> boxes = fpk::edit::facesFor(photo, image);
                std::cout << "faces " << boxes.size() << '\n';
                for (const std::array<int, 4> &box : boxes) {
                    std::cout << box[0] << ' ' << box[1] << ' ' << box[2] << ' ' << box[3] << '\n';
                }
            }
            return 0;
        }
        return usage();
    } catch (const std::exception &ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-auto_scene_notes", editAutoSceneNotes);
