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
std::string presetPanelJson(const std::string &filePath);
// Fixed 2x2 working-space samples, one line of float32 hex bits per operation.
std::string spaceProbe();
// Spline tables for a panel curve string, or "para:s,d,l,h,ss,ms,hs".
std::string curveProbe(const std::string &text);
bool writeSplineTable(const std::string &curveText, const std::string &outF32);
bool writeComposedLut(const std::string &stagesJson, const std::string &outF32);
}
