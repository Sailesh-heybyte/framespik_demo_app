// edit-auto-event <folder> <out.json>
//
// The folder is both the photo directory and the event directory (auto-event.json
// is written in it). Photos are the image files directly inside the folder, in
// file-name order. Style is natural, the default start() passes to _run.
#include "registry.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "auto_event.h"
#include "pyjson.h"

namespace {

std::string lowerSuffix(const std::filesystem::path &path) {
    std::string suffix = path.extension().string();
    for (char &ch : suffix)
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    return suffix;
}

bool imageFile(const std::filesystem::path &path) {
    // open_image.py IMAGE_EXTS: JPEG, TIFF, RAW_EXTS, png, webp.
    static const char *kSuffixes[] = {
        ".jpg", ".jpeg", ".tif", ".tiff", ".png", ".webp", ".cr2", ".cr3", ".crw", ".nef", ".nrw", ".arw", ".srf",
        ".sr2",  ".dng", ".raf", ".rw2",  ".rwl", ".orf",  ".pef", ".raw", ".srw", ".3fr", ".fff", ".iiq", ".erf",
        ".mos",  ".mrw", ".x3f", ".kdc"};
    const std::string suffix = lowerSuffix(path);
    for (const char *name : kSuffixes)
        if (suffix == name) return true;
    return false;
}

int editAutoEvent(int argc, char **argv) {
    if (argc < 4) {
        std::cerr << "usage: fpk_probe edit-auto-event <folder> <out.json>\n";
        return 2;
    }
    const std::filesystem::path folder(argv[2]);
    std::vector<std::string> photos;
    try {
        if (!std::filesystem::is_directory(folder)) {
            std::cerr << "No photos to edit.\n";
            return 2;
        }
        for (const std::filesystem::directory_entry &entry : std::filesystem::directory_iterator(folder)) {
            if (!entry.is_regular_file() || !imageFile(entry.path())) continue;
            photos.push_back(entry.path().string());
        }
    } catch (const std::exception &ex) {
        std::cerr << ex.what() << '\n';
        return 2;
    }
    std::sort(photos.begin(), photos.end(), [](const std::string &a, const std::string &b) {
        auto name = [](std::string path) {
            while (!path.empty() && (path.back() == '/' || path.back() == '\\')) path.pop_back();
            const auto slash = path.find_last_of("/\\");
            return slash == std::string::npos ? path : path.substr(slash + 1);
        };
        const std::string left = name(a);
        const std::string right = name(b);
        if (left != right) return left < right;
        return a < b;
    });
    if (photos.empty()) {
        std::cerr << "No photos to edit.\n";
        return 2;
    }
    try {
        const fpk::editjson::Json result = fpk::edit::runAutoEvent(photos, folder.string(), "natural");
        std::ofstream out(argv[3], std::ios::binary);
        if (!out) {
            std::cerr << "could not write " << argv[3] << '\n';
            return 2;
        }
        out << fpk::edit::jsonDumps(result, -1);
        return 0;
    } catch (const std::exception &ex) {
        std::cerr << ex.what() << '\n';
        return 2;
    }
}

}  // namespace

FPK_PROBE("edit-auto-event", editAutoEvent)
