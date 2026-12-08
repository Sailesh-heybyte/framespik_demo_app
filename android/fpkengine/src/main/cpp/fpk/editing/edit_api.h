// fpk/editing/edit_api.h
#pragma once
#include <string>
#include <vector>
namespace fpk::edit {
void setEditDataPath(const std::string &path);
std::string listPresets();
std::string importPreset(const std::string &filePath);
std::string renderEdit(const std::string &photoPath, const std::string &panelJson, const std::string &outPath, int maxEdge);
std::string sidecarText(const std::string &photoPath, const std::string &panelJson);
std::string autoEvent(const std::vector<std::string> &photos, const std::string &eventDir, const std::string &optionsJson);
// Debug harness. Lists the fixed cases and writes manifest.json. It does not render.
std::string editSelfTest(const std::string &inputDir, const std::string &outDir);
// probes
std::string presetJsonForFile(const std::string &filePath);
bool writeSplineTable(const std::string &curveText, const std::string &outF32);
bool writeComposedLut(const std::string &stagesJson, const std::string &outF32);
}
