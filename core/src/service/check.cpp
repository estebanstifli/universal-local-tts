#include "utts/core/service/check.h"

#include <fstream>

#include <nlohmann/json.hpp>

#include "utts/core/error.h"
#include "utts/core/platform/platform.h"

namespace utts {

namespace {

using json = nlohmann::json;

json to_json(const CheckTarget & target) {
    return {{"backend", target.backend}, {"device", target.device}, {"threads", target.threads}, {"name", target.name}, {"kind", target.kind}};
}

CheckTarget target_from(const json & node) {
    CheckTarget target;
    if (!node.is_object()) return target;
    target.backend = node.value("backend", "cpu");
    target.device = node.value("device", 0);
    target.threads = node.value("threads", 0);
    target.name = node.value("name", "");
    target.kind = node.value("kind", "");
    return target;
}

json to_json(const CheckResult & result) {
    return {{"target", to_json(result.target)},
            {"error", result.error},
            {"backend", result.backend},
            {"load_ms", result.load_ms},
            {"first_synth_ms", result.first_synth_ms},
            {"first_audio_ms", result.first_audio_ms},
            {"synth_ms", result.synth_ms},
            {"audio_ms", result.audio_ms},
            {"memory_mb", result.memory_mb}};
}

CheckResult result_from(const json & node) {
    CheckResult result;
    if (!node.is_object()) return result;
    result.target = target_from(node.value("target", json::object()));
    result.error = node.value("error", "");
    result.backend = node.value("backend", "");
    result.load_ms = node.value("load_ms", 0.0);
    result.first_synth_ms = node.value("first_synth_ms", 0.0);
    result.first_audio_ms = node.value("first_audio_ms", 0.0);
    result.synth_ms = node.value("synth_ms", 0.0);
    result.audio_ms = node.value("audio_ms", 0.0);
    result.memory_mb = node.value("memory_mb", 0.0);
    return result;
}

void write(const std::filesystem::path & file, const json & root) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    // Whole or not at all: whoever reads it may be doing so now.
    std::filesystem::path part = file;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        if (!out) throw Error(ErrorCode::IoError, "cannot write " + platform::utf8_from_path(file));
        out << root.dump(2) << "\n";
        if (!out) throw Error(ErrorCode::IoError, "cannot write " + platform::utf8_from_path(file));
    }
    std::filesystem::rename(part, file, ec);
    if (ec) {
        std::filesystem::remove(part, ec);
        throw Error(ErrorCode::IoError, "cannot write " + platform::utf8_from_path(file));
    }
}

json read(const std::filesystem::path & file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return json();
    json root = json::parse(in, nullptr, false, true);
    return root.is_discarded() ? json() : root;
}

}  // namespace

const char * to_string(CheckReport::State state) noexcept {
    switch (state) {
        case CheckReport::State::None: return "none";
        case CheckReport::State::Running: return "running";
        case CheckReport::State::Done: return "done";
        case CheckReport::State::Cancelled: return "cancelled";
        case CheckReport::State::Failed: return "failed";
    }
    return "none";
}

int fastest(const std::vector<CheckResult> & results) {
    int processor = -1;
    int card = -1;
    for (size_t i = 0; i < results.size(); ++i) {
        const CheckResult & result = results[i];
        if (!result.ok()) continue;
        int & best = result.target.on_processor() ? processor : card;
        const double margin = result.target.on_processor() ? 0.95 : 1.0;
        if (best < 0 || result.rtf() < results[static_cast<size_t>(best)].rtf() * margin) best = static_cast<int>(i);
    }
    if (card >= 0 && (processor < 0 || results[static_cast<size_t>(card)].rtf() <= 0.8 * results[static_cast<size_t>(processor)].rtf())) {
        return card;
    }
    return processor;
}

void save_measurement(const std::filesystem::path & file, const CheckResult & result) { write(file, to_json(result)); }

CheckResult load_measurement(const std::filesystem::path & file) {
    const json root = read(file);
    if (!root.is_object() || !root.contains("target")) {
        throw Error(ErrorCode::IoError, "no measurement in " + platform::utf8_from_path(file));
    }
    return result_from(root);
}

void save_check(const std::filesystem::path & file, const CheckReport & report) {
    if (file.empty()) return;
    json results = json::array();
    for (const CheckResult & result : report.results) results.push_back(to_json(result));
    write(file, {{"state", to_string(report.state)},
                 {"model", report.model},
                 {"voice", report.voice},
                 {"at", report.at},
                 {"engine", report.engine},
                 {"program", report.program},
                 {"backend", report.backend},
                 {"device", report.device},
                 {"threads", report.threads},
                 {"current", report.current},
                 {"results", results},
                 {"best", report.best}});
}

CheckReport load_check(const std::filesystem::path & file) {
    CheckReport report;
    if (file.empty()) return report;
    const json root = read(file);
    if (!root.is_object() || root.value("state", "") != "done" || !root.contains("results") || !root["results"].is_array()) return report;
    report.state = CheckReport::State::Done;
    report.model = root.value("model", "");
    report.voice = root.value("voice", "");
    report.at = root.value("at", "");
    report.engine = root.value("engine", "");
    report.program = root.value("program", "");
    report.backend = root.value("backend", "cpu");
    report.device = root.value("device", -1);
    report.threads = root.value("threads", 0);
    for (const json & node : root["results"]) report.results.push_back(result_from(node));
    report.steps = report.results.size();
    const int count = static_cast<int>(report.results.size());
    report.current = root.value("current", -1);
    if (report.current >= count) report.current = -1;
    report.best = root.value("best", -1);
    if (report.best >= count) report.best = -1;
    return report;
}

}  // namespace utts
