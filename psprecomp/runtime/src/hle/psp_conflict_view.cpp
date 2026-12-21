#include "psp_conflict_view.h"

#include <cstdio>
#include <ctime>

namespace psp_saves {

namespace {
std::string two(int v) { char b[8]; std::snprintf(b, sizeof b, "%02d", v); return b; }
std::string when(time_t t) {
    if (t <= 0) return "?";
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    static const char* const mon[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    return std::to_string(tmv.tm_mday) + " " + mon[tmv.tm_mon % 12] + " " + std::to_string(tmv.tm_year + 1900) + " " + two(tmv.tm_hour) + ":" + two(tmv.tm_min);
}
// Dissidia's SAVEDATA_DETAIL, one line: "Date:  17/04/2013 10:59:07 PLAYER: Ender Time:  233". The value after `tag`, up to the next tag.
std::string detail_field(const std::string& d, const std::string& tag, const std::string& next) {
    const size_t p = d.find(tag);
    if (p == std::string::npos) return "";
    size_t b = p + tag.size();
    size_t e = next.empty() ? std::string::npos : d.find(next, b);
    std::string v = d.substr(b, e == std::string::npos ? std::string::npos : e - b);
    while (!v.empty() && (v.front() == ' ')) v.erase(v.begin());
    while (!v.empty() && (v.back() == ' ')) v.pop_back();
    return v;
}
}  // namespace

std::string summary_value(const std::string& s, const std::string& key) {
    size_t p = 0;
    while (p < s.size()) {
        size_t e = s.find(';', p);
        if (e == std::string::npos) e = s.size();
        const std::string kv = s.substr(p, e - p);
        const size_t eq = kv.find('=');
        if (eq != std::string::npos && kv.compare(0, eq, key) == 0) return kv.substr(eq + 1);
        p = e + 1;
    }
    return "";
}

Compare compare_conflict(const std::string& slot_label, const std::string& local_device, const psp_savemgr::SaveInfo* mine,
                         const std::string& local_summary, const psp_cloud::Item& c, int more_conflicts) {
    Compare r;
    const std::string dev = local_device.empty() ? "this device" : local_device;
    const std::string other = c.remote.device_name.empty() ? "another device" : c.remote.device_name;
    r.local_time = mine ? mine->mtime : c.local_mtime;
    r.cloud_time = c.remote.mtime;
    r.local_newer = r.local_time >= r.cloud_time;
    const std::string ld = mine ? psp_savemgr::one_line(!mine->detail.empty() ? mine->detail : mine->savetitle) : "";
    const std::string rd = psp_savemgr::one_line(!c.remote.detail.empty() ? c.remote.detail : c.remote.savetitle);

    auto add = [&](const std::string& label, const std::string& l, const std::string& cl) {
        CompareRow row;
        row.label = label;
        row.local = l.empty() ? "?" : l;
        row.cloud = cl.empty() ? "?" : cl;
        row.differs = row.local != row.cloud;
        r.rows.push_back(row);
    };
    {   // when it was saved (always differs, in practice): the newer one is marked
        CompareRow row;
        row.label = "Saved";
        row.local = when(r.local_time) + (r.local_newer && r.local_time != r.cloud_time ? " (newer)" : "");
        row.cloud = when(r.cloud_time) + (!r.local_newer ? " (newer)" : "");
        row.differs = r.local_time != r.cloud_time;
        r.rows.push_back(row);
    }
    const std::string lp = detail_field(ld, "PLAYER:", "Time:"), rp = detail_field(rd, "PLAYER:", "Time:");
    const std::string lt = detail_field(ld, "Time:", ""), rt = detail_field(rd, "Time:", "");
    if (!lp.empty() || !rp.empty()) add("Player", lp, rp);
    if (!lt.empty() || !rt.empty()) add("Play time", lt, rt);
    if (lp.empty() && rp.empty() && lt.empty() && rt.empty() && (!ld.empty() || !rd.empty())) add("Description", ld, rd);   // another game: its own words
    const std::string& rs = c.remote.summary;
    struct F { const char* key; const char* label; };
    static const F fields[] = {{"chars", "Characters"}, {"sumlv", "Levels, all added"}, {"exp", "Experience, all added"}, {"abil", "Abilities learned"}};
    {
        std::string lm = summary_value(local_summary, "maxlv"), rm = summary_value(rs, "maxlv");
        const std::string ln = summary_value(local_summary, "maxname"), rn = summary_value(rs, "maxname");
        if (!lm.empty() || !rm.empty()) add("Highest level", lm.empty() ? "" : "Lv " + lm + (ln.empty() ? "" : " (" + ln + ")"), rm.empty() ? "" : "Lv " + rm + (rn.empty() ? "" : " (" + rn + ")"));
    }
    for (const F& f : fields) {
        const std::string a = summary_value(local_summary, f.key), b = summary_value(rs, f.key);
        if (!a.empty() || !b.empty()) add(f.label, a, b);
    }
    bool have_summary = !local_summary.empty() || !rs.empty();
    r.title = "Save conflict: " + slot_label;
    std::string t = slot_label + " changed on this device and in the cloud since the last sync, so nothing was overwritten.\n";
    t += "This device (" + dev + ")   |   Cloud (from " + other + ")\n";
    for (const CompareRow& row : r.rows) t += row.label + ": " + row.local + "   |   " + row.cloud + (row.differs ? "   *" : "") + "\n";
    if (!have_summary) t += "(The characters and levels are not shown: the save list has not been opened yet this session, or the cloud copy was uploaded by an older version.)\n";
    else if (rs.empty()) t += "(The cloud copy was uploaded by an older version: its characters and levels are not known.)\n";
    t += "* differs. The copy you do not keep is backed up, so you can switch back.";
    if (more_conflicts > 0) t += "\n" + std::to_string(more_conflicts) + (more_conflicts == 1 ? " more save needs" : " more saves need") + " a choice after this one.";
    r.text = t;
    return r;
}

}  // namespace psp_saves
