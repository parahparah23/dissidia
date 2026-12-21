// The cloud conflict popup's content: how this device's copy of a save and the cloud's copy differ (when saved, player,
// play time, and what the game module's save summary says: characters, levels, experience, abilities).
#pragma once

#include "psp_cloudsync.h"
#include "psp_savemgr.h"

#include <string>
#include <vector>

namespace psp_saves {

struct CompareRow {
    std::string label, local, cloud;
    bool differs = false;
};
struct Compare {
    std::string title;        // the dialog's title: "Save conflict: Game data 00"
    std::string text;         // the dialog's body (several lines)
    std::vector<CompareRow> rows;
    bool local_newer = true;  // this device's copy was saved last
    time_t local_time = 0, cloud_time = 0;
};

// "key=value;key=value" -> value ("" when missing).
std::string summary_value(const std::string& summary, const std::string& key);
// `mine`: this device's save (null when it cannot be read); `local_summary`: psp_savemgr::save_summary of it; `c`: the conflict item
// (c.remote = the cloud copy's metadata).
Compare compare_conflict(const std::string& slot_label, const std::string& local_device, const psp_savemgr::SaveInfo* mine,
                         const std::string& local_summary, const psp_cloud::Item& c, int more_conflicts = 0);

}  // namespace psp_saves
