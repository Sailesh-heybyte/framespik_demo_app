#include "registry.h"
#include "io.h"

#include "edit_profiles.h"
#include "raw_file.h"

#include <cstdio>
#include <exception>
#include <string>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {

void binaryStdout() {
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
#endif
}

void line(const std::string &text) {
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fputc('\n', stdout);
}

void blob(const std::string &text) {
    line(std::to_string(text.size()));
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fputc('\n', stdout);
}

fpk::editjson::Json stringField(const char *text) {
    fpk::editjson::Json value;
    value.type = fpk::editjson::Json::Type::String;
    value.s = text;
    return value;
}

fpk::editjson::Json lookObject(const char *uuid, const char *name) {
    fpk::editjson::Json look;
    look.type = fpk::editjson::Json::Type::Object;
    if (uuid) look.o.push_back({"uuid", stringField(uuid)});
    if (name) look.o.push_back({"name", stringField(name)});
    return look;
}

void writeLut(const std::string &path, const fpk::edit::BakedLut &lut) { fpk::probe::writePx(path, lut.tiles); }

int editProfile(int argc, char **argv) {
    if (argc < 4 || argv[2] == nullptr || argv[3] == nullptr) {
        std::fprintf(stderr, "edit-profile <name> <photo>\n");
        return 2;
    }
    binaryStdout();
    try {
        const std::string name = argv[2];
        const bool raw = fpk::img::isRawPath(argv[3]);
        line("FPK-EDIT-PROFILE 1");
        line(raw ? "raw 1" : "raw 0");
        line("list");
        blob(fpk::edit::pythonDumps(fpk::edit::listProfiles(raw)));
        auto entry = fpk::edit::profileEntry(name);
        if (!entry) {
            line("entry 0");
        } else {
            line("entry 1");
            blob(entry->id);
            blob(entry->name);
            blob(entry->group);
            blob(entry->source);
            blob(entry->uuid);
            blob(entry->path);
            line(entry->supportsAmount ? "supports 1" : "supports 0");
            line(entry->monochrome ? "mono 1" : "mono 0");
            line(entry->outputReferred ? "output 1" : "output 0");
            line(entry->sceneReferred ? "scene 1" : "scene 0");
            blob(entry->copyright);
            blob(entry->sortName);
            blob(entry->lookKey);
            blob(entry->rgbKey);
            line("rgbamount " + fpk::probe::hexFloat64(entry->rgbAmount));
        }
        const double amounts[] = {0, 50, 100, 200, 250, -10, 12.5};
        const char *labels[] = {"0", "50", "100", "200", "250", "-10", "12.5"};
        for (int i = 0; i < 7; ++i) {
            line(std::string("amount ") + labels[i]);
            auto layer = fpk::edit::profileLayer(name, amounts[i]);
            if (!layer) {
                line("layer 0");
            } else {
                line("layer 1");
                line(layer->monochrome ? "mono 1" : "mono 0");
                line("scale " + fpk::probe::hexFloat64(layer->scale));
                line(layer->hasLook ? "look 1" : "look 0");
                line(layer->hasRgb ? "rgb 1" : "rgb 0");
                line("panel");
                blob(fpk::edit::pythonDumps(layer->panel));
                std::string lookPath;
                if (layer->hasLook) {
                    lookPath = "fpk-edit-profile-look-" + std::to_string(i) + ".px";
                    writeLut(lookPath, layer->lookLut);
                }
                line("lookpx");
                blob(lookPath);
                std::string rgbPath;
                if (layer->hasRgb) {
                    rgbPath = "fpk-edit-profile-rgb-" + std::to_string(i) + ".px";
                    writeLut(rgbPath, layer->rgbLut);
                }
                line("rgbpx");
                blob(rgbPath);
            }
            auto xmp = fpk::edit::lookXmp(name, amounts[i], raw);
            line("xml");
            blob(xmp.first);
            line("extra " + std::to_string(xmp.second.size()));
            for (const auto &item : xmp.second) {
                blob(item.first);
                blob(item.second);
            }
        }
        line("idfor 7");
        const char *uuids[] = {"B952C231111CD8E0ECCF14B86BAA7077", "", "", "", "0CFE8F8AB5F63B2A73CE0B0077D20817", "not-a-uuid", nullptr};
        const char *names[] = {"Adobe Color", "Adobe Landscape", "monochrome", "Color", "nope", "color", nullptr};
        for (int i = 0; i < 7; ++i) blob(fpk::edit::profileIdForLook(lookObject(uuids[i], names[i]), ""));
        line("END");
        std::fflush(stdout);
        return 0;
    } catch (const std::exception &ex) {
        std::fprintf(stderr, "%s\n", ex.what());
        return 1;
    }
}

}  // namespace

FPK_PROBE("edit-profile", editProfile);
