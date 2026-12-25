// What the player has chosen for this game in Steam's workshop.
#include "calls.h"

namespace {

struct Item {
    u64 id;
    u32 state;
    u64 size;
    std::string folder;
    u32 when;
};
std::vector<Item> items;

constexpr u32 Installed = 4, NeedsUpdate = 8;

const Item* item(u64 id) {
    for (const Item& one : items)
        if (one.id == id) return &one;
    return nullptr;
}

}  // namespace

void takeWorkshop(Reader& in) {
    items.clear();
    for (u32 n = in.count(); n; n--) {
        Item one;
        one.id = in.take<u64>();
        one.state = in.take<u32>();
        one.size = in.take<u64>();
        one.folder = in.text();
        one.when = in.take<u32>();
        items.push_back(std::move(one));
    }
}

int UGC::GetNumSubscribedItems() {
    Locked lock;
    return int(items.size());
}
int UGC::GetNumSubscribedItems(u8) { return GetNumSubscribedItems(); }
int UGC::GetSubscribedItems(u64* into, int count) {
    Locked lock;
    int given = 0;
    if (into)
        for (const Item& one : items)
            if (given < count) into[given++] = one.id;
    return given;
}
int UGC::GetSubscribedItems(u64* into, int count, u8) { return GetSubscribedItems(into, count); }
int UGC::GetItemState(u64 id) {
    Locked lock;
    const Item* found = item(id);
    return found ? int(found->state) : 0;
}

bool UGC::GetItemInstallInfo(u64 id, u64* size, char* folder, int room) { return GetItemInstallInfo(id, size, folder, room, nullptr); }
bool UGC::GetItemInstallInfo(u64 id, u64* size, char* folder, int room, u32* when) {
    Locked lock;
    const Item* found = item(id);
    if (!found || !(found->state & Installed)) return false;
    if (size) *size = found->size;
    copy(found->folder, folder, room);
    if (when) *when = found->when;
    return true;
}
bool UGC::GetItemInstallInfoBool(u64 id, u64* size, char* folder, int room, bool* old) {
    if (old) *old = false;
    return GetItemInstallInfo(id, size, folder, room, nullptr);
}
bool UGC::GetItemUpdateInfo(u64 id, bool* needed, bool* running, u64* done, u64* all) {
    Locked lock;
    const Item* found = item(id);
    if (needed) *needed = found && found->state & NeedsUpdate;
    if (running) *running = false;
    if (done) *done = 0;
    if (all) *all = 0;
    return found;
}
bool UGC::GetItemDownloadInfo(u64, u64* done, u64* all) {
    if (done) *done = 0;
    if (all) *all = 0;
    return false;
}
