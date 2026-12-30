#include "app/pages/landing_instrument_model.h"

#include "app/pages/landing_filter.h"
#include "runtime/instrument_host/instrument_loader.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <utility>

using caliper_host::InstrumentEntry;
using caliper_host::InstrumentLoader;
using caliper_host::InstrumentStatus;
using caliper_host::matches_filter_terms;
using caliper_host::split_filter_terms;

namespace {

// Case-insensitive compare that orders digit runs by value, so version
// 0.10.0 sorts after 0.9.0 and "Scope 2" before "Scope 10".
int natural_compare(const std::string& a, const std::string& b) {
    auto digit = [](char c) { return std::isdigit((unsigned char)c) != 0; };
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            size_t ie = i, je = j;
            while (ie < a.size() && digit(a[ie])) ++ie;
            while (je < b.size() && digit(b[je])) ++je;
            while (i + 1 < ie && a[i] == '0') ++i;   // value, not spelling
            while (j + 1 < je && b[j] == '0') ++j;
            if (ie - i != je - j) return ie - i < je - j ? -1 : 1;
            if (int c = a.compare(i, ie - i, b, j, je - j)) return c < 0 ? -1 : 1;
            i = ie;
            j = je;
            continue;
        }
        const int ca = std::tolower((unsigned char)a[i]);
        const int cb = std::tolower((unsigned char)b[j]);
        if (ca != cb) return ca < cb ? -1 : 1;
        ++i;
        ++j;
    }
    if (i < a.size()) return 1;
    if (j < b.size()) return -1;
    return 0;
}

int status_rank(InstrumentStatus s) {
    switch (s) {
        case InstrumentStatus::Closing:
        case InstrumentStatus::Active:      return 0;
        case InstrumentStatus::Ready:       return 1;
        case InstrumentStatus::Refused:     return 2;
        case InstrumentStatus::Failed:      return 3;
        case InstrumentStatus::Quarantined: return 4;
        case InstrumentStatus::Shadowed:    return 5;
    }
    return 6;
}

}  // namespace

bool LandingInstrumentModel::launchable(const InstrumentEntry& e) { return e.status == InstrumentStatus::Ready; }

// One of the open project's own instruments: a blueprint-based instrument of
// the open workspace, which the project's workspace shows and the start screen
// does not; every other entry is an installed instrument, listed in Instruments.
bool LandingInstrumentModel::project_instrument(const InstrumentLoader& loader, int i) {
    return loader.at(i).manifest.kind == caliper_host::InstrumentKind::Blueprint && loader.in_workspace(i) &&
           loader.at(i).manifest.tag != "Demo";
}

int LandingInstrumentModel::selected_index() const {
    if (pending_select_ >= 0) return pending_select_;
    return sel_instrument_;
}

void LandingInstrumentModel::request_selection(int index) {
    pending_select_ = index;
    if (index < 0) sel_instrument_ = -1;
}

void LandingInstrumentModel::resolve_selection(const InstrumentLoader* loader) {
    const int count = loader ? loader->count() : 0;
    if (pending_select_ >= 0 && pending_select_ < count && !project_instrument(*loader, pending_select_))
        sel_instrument_ = pending_select_;
    pending_select_ = -2;
    if (sel_instrument_ >= count) sel_instrument_ = -1;
}

bool LandingInstrumentModel::keep_selection(const InstrumentLoader* loader) {
    const auto& rows = instrument_rows_;
    if (rows.empty() || std::find(rows.begin(), rows.end(), sel_instrument_) != rows.end()) return false;
    int pick = rows.front();
    if (sel_instrument_ < 0 && loader) {
        for (const int i : rows) {
            if (launchable(loader->at(i))) {
                pick = i;
                break;
            }
        }
    }
    sel_instrument_ = pick;
    return true;
}

void LandingInstrumentModel::activate(const InstrumentLoader* loader) {
    const auto& rows = instrument_rows_;
    const bool visible = std::find(rows.begin(), rows.end(), sel_instrument_) != rows.end();
    const int target = visible ? sel_instrument_ : (rows.empty() ? -1 : rows.front());
    if (target >= 0 && loader && launchable(loader->at(target))) {
        sel_instrument_ = target;
        pending_launch_ = target;
    }
}

void LandingInstrumentModel::clear_rows() {
    rows_.clear();
    instrument_rows_.clear();
    project_instruments_ = 0;
}

bool LandingInstrumentModel::set_sort(int column, bool descending) {
    if (column == sort_column_ && descending == sort_descending_) return false;
    sort_column_ = column;
    sort_descending_ = descending;
    return true;
}

void LandingInstrumentModel::rebuild(const InstrumentLoader& loader, const std::string& command,
                                     const std::function<const std::string&(int)>& id_for) {
    // Space-separated terms, all of which must appear (case-insensitive) in
    // the name, id or tag: "embed train" narrows the way a terminal filter
    // does; a single term is a plain substring match.
    const std::vector<std::string> terms = split_filter_terms(command);

    rows_.clear();
    for (int i = 0; i < loader.count(); ++i) {
        const auto& m = loader.at(i).manifest;
        if (m.tag == "Demo" && loader.at(i).status == InstrumentStatus::Shadowed) continue;
        if (!terms.empty()) {
            const std::string fields = m.name + '\n' + m.id + '\n' + m.tag + '\n' +
                                       id_for(i);
            if (!matches_filter_terms(terms, fields)) continue;
        }
        rows_.push_back(i);
    }

    // The table's sort column first, then tag, then name; stable, so equal
    // rows keep the loader's order and nothing reshuffles between frames.
    const int column = sort_column_;
    const bool descending = sort_descending_;
    auto key_compare = [&](int ia, int ib) {
        const auto& a = loader.at(ia);
        const auto& b = loader.at(ib);
        switch (column) {
            case kName:    return natural_compare(a.manifest.name, b.manifest.name);
            case kId:      return natural_compare(id_for(ia), id_for(ib));
            case kVersion:
                return natural_compare(a.manifest.version, b.manifest.version);
            case kStatus:  return status_rank(a.status) - status_rank(b.status);
            default:       return natural_compare(a.manifest.tag, b.manifest.tag);
        }
    };
    std::stable_sort(rows_.begin(), rows_.end(), [&](int ia, int ib) {
        const InstrumentEntry& a = loader.at(ia);
        const InstrumentEntry& b = loader.at(ib);
        if (int c = key_compare(ia, ib)) return descending ? c > 0 : c < 0;
        if (int c = natural_compare(a.manifest.tag, b.manifest.tag)) return c < 0;
        return natural_compare(a.manifest.name, b.manifest.name) < 0;
    });

    // The installed instruments (Instruments), without the open project's own,
    // which its workspace shows.
    instrument_rows_.clear();
    for (const int i : rows_)
        if (!project_instrument(loader, i)) instrument_rows_.push_back(i);
    project_instruments_ = 0;
    for (int i = 0; i < loader.count(); ++i) project_instruments_ += project_instrument(loader, i);
}

int LandingInstrumentModel::take_launch() {
    return std::exchange(pending_launch_, -1);
}

int LandingInstrumentModel::take_restart() {
    return std::exchange(pending_restart_, -1);
}
