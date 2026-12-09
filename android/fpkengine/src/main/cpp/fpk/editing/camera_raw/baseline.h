// Baseline exposure: how much brighter Camera Raw opens a camera's raws.
// desktop v5.0.3 camera_raw/baseline.py
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace fpk::edit {

// dng_baseline (baseline.py:35). None when the file is not a readable DNG
// or it has no BaselineExposure samples.
std::optional<double> dngBaseline(const std::string &path);

// converter_path (baseline.py:50). The first candidate that is a file.
std::optional<std::string> converterPath();

// warm (baseline.py:113). paths is the desktop iterable of paths, same order.
void warm(const std::vector<std::string> &paths);

// warm_in_background (baseline.py:136). Starts the daemon thread and returns.
// The thread is detached. joinWarmThreads is not a desktop function: the probe
// calls it so this process does not exit before that thread finishes.
void warmInBackground(const std::vector<std::string> &paths);
void joinWarmThreads();

// baseline_exposure (baseline.py:142). Stops Camera Raw adds for this raw file.
double baselineExposure(const std::string &path, const std::string &camera);

// _remember (baseline.py:80). The probe writes the store without Adobe DNG Converter.
void remember(const std::string &camera, double value);

}  // namespace fpk::edit
