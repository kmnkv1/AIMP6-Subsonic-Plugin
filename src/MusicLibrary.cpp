#include <algorithm>
#include <cwchar>
#include <unordered_set>

#include <windows.h>
#include <oleauto.h>

#include "Common.h"
#include "Library.h"
#include "Plugin.h"

using L10n::Tr;

namespace {

const wchar_t* kStorageId = L"aimp_subsonic.storage";
const wchar_t* kStorageCaption = L"Subsonic";
// Not the 1.0.0 id ("aimp_subsonic.grouping.default"): profiles written by 1.0.0 keep a
// user preset under that id which points at fields that no longer exist.
const wchar_t* kGroupingPresetId = L"aimp_subsonic.tree";
const wchar_t* kFieldNode = L"SubsonicNode";

enum class Field {
    Unknown, Id, FileName, FileSize, Duration, Title, Artist, Album, AlbumArtist, Genre, Year,
    TrackNumber, DiskNumber, Format, UserMark, Bitrate, Added, Node,
};

struct FieldDef {
    const wchar_t* name;
    Field field;
    int type;
    int flags;
};

// Names match AIMP's own library fields where possible, so AIMP localises the column captions.
// The first twelve keep their 1.0.0 positions: saved column layouts refer to fields by index.
const FieldDef kFields[] = {
    { AIMPML_RESERVED_FIELD_ID, Field::Id, AIMPML_FIELDTYPE_STRING, AIMPML_FIELDFLAG_INTERNAL | AIMPML_FIELDFLAG_REQUIRED },
    { AIMPML_RESERVED_FIELD_FILENAME, Field::FileName, AIMPML_FIELDTYPE_FILENAME, AIMPML_FIELDFLAG_REQUIRED },
    { AIMPML_RESERVED_FIELD_FILESIZE, Field::FileSize, AIMPML_FIELDTYPE_FILESIZE, 0 },
    { AIMPML_RESERVED_FIELD_DURATION, Field::Duration, AIMPML_FIELDTYPE_DURATION, 0 },
    { L"Title", Field::Title, AIMPML_FIELDTYPE_STRING, AIMPML_FIELDFLAG_FILTERING },
    { L"Artist", Field::Artist, AIMPML_FIELDTYPE_STRING, AIMPML_FIELDFLAG_FILTERING },
    { L"Album", Field::Album, AIMPML_FIELDTYPE_STRING, AIMPML_FIELDFLAG_FILTERING },
    { L"AlbumArtist", Field::AlbumArtist, AIMPML_FIELDTYPE_STRING, AIMPML_FIELDFLAG_FILTERING | AIMPML_FIELDFLAG_REQUIRED },
    { L"Genre", Field::Genre, AIMPML_FIELDTYPE_STRING, AIMPML_FIELDFLAG_FILTERING },
    { L"Year", Field::Year, AIMPML_FIELDTYPE_INT32, AIMPML_FIELDFLAG_FILTERING },
    { L"TrackNumber", Field::TrackNumber, AIMPML_FIELDTYPE_STRING, AIMPML_FIELDFLAG_REQUIRED },
    { L"DiskNumber", Field::DiskNumber, AIMPML_FIELDTYPE_STRING, AIMPML_FIELDFLAG_REQUIRED },
    { L"FileFormat", Field::Format, AIMPML_FIELDTYPE_STRING, AIMPML_FIELDFLAG_FILTERING },
    { AIMPML_RESERVED_FIELD_USERMARK, Field::UserMark, AIMPML_FIELDTYPE_INT32, 0 },
    { L"Bitrate", Field::Bitrate, AIMPML_FIELDTYPE_INT32, 0 },
    { L"Added", Field::Added, AIMPML_FIELDTYPE_DATETIME, 0 },
    { kFieldNode, Field::Node, AIMPML_FIELDTYPE_STRING,
        AIMPML_FIELDFLAG_INTERNAL | AIMPML_FIELDFLAG_GROUPING | AIMPML_FIELDFLAG_FILTERING },
};

Field FieldByName(const std::wstring& name) {
    for (const auto& def : kFields) {
        if (_wcsicmp(def.name, name.c_str()) == 0) {
            return def.field;
        }
    }
    return Field::Unknown;
}

std::wstring NumberOrEmpty(int value) {
    return value > 0 ? std::to_wstring(value) : std::wstring();
}

std::wstring Upper(std::wstring value) {
    for (auto& ch : value) {
        ch = static_cast<wchar_t>(towupper(ch));
    }
    return value;
}

// "2026-09-23T06:03:10.2125Z" -> OLE automation date (the same as Delphi's TDateTime).
double IsoToOleDate(const std::wstring& iso) {
    SYSTEMTIME time{};
    if (swscanf_s(iso.c_str(), L"%hu-%hu-%huT%hu:%hu:%hu", &time.wYear, &time.wMonth, &time.wDay,
        &time.wHour, &time.wMinute, &time.wSecond) < 3) {
        return 0.0;
    }
    SYSTEMTIME local{};
    if (SystemTimeToTzSpecificLocalTime(nullptr, &time, &local)) {
        time = local;
    }
    double result = 0.0;
    return SystemTimeToVariantTime(&time, &result) ? result : 0.0;
}

// A VARIANT that is cleared when it goes out of scope.
struct Variant : VARIANT {
    Variant() { VariantInit(this); }
    explicit Variant(const std::wstring& text) : Variant() {
        vt = VT_BSTR;
        bstrVal = SysAllocString(text.c_str());
    }
    ~Variant() { VariantClear(this); }
    Variant(const Variant&) = delete;
    Variant& operator=(const Variant&) = delete;
};
static_assert(sizeof(Variant) == sizeof(VARIANT)); // an array of them is an array of VARIANT

// The rows of every selection are stepped through alike; a selection is never empty.
BOOL NextRowOf(size_t& row, size_t count) {
    if (row + 1 >= count) {
        return FALSE;
    }
    ++row;
    return TRUE;
}

std::wstring VariantToWString(const VARIANT& value) {
    if (value.vt == VT_BSTR && value.bstrVal) {
        return std::wstring(value.bstrVal, SysStringLen(value.bstrVal));
    }
    if ((value.vt == VT_UNKNOWN || value.vt == VT_DISPATCH) && value.punkVal) {
        if (const auto text = As<IAIMPString>(value.punkVal, IID_IAIMPString)) {
            return FromAimpString(text.Get());
        }
    }
    Variant text;
    if (value.vt != VT_EMPTY && value.vt != VT_NULL &&
        SUCCEEDED(VariantChangeType(&text, &value, 0, VT_BSTR)) && text.bstrVal) {
        return std::wstring(text.bstrVal, SysStringLen(text.bstrVal));
    }
    return {};
}

// GetValueAsVariant fills a VARIANT in place. The 5.40 C++ header declared it as
// VARIANT**; code written to that declaration read the variant type tag as a pointer,
// and AIMP 6, which returns an empty BSTR for an unset search string, made 1.0.0
// fault inside every GetData call. The 6.00 header declares it correctly.
// AIMP keeps the search string as an object: GetValueAsVariant gives VT_EMPTY for it,
// so a text property is read as an IAIMPString when the variant is empty.
std::wstring ReadVariantProperty(IAIMPPropertyList2* list, int propertyId) {
    if (!list) {
        return {};
    }
    Variant value;
    if (SUCCEEDED(list->GetValueAsVariant(propertyId, &value))) {
        if (std::wstring text = VariantToWString(value); !text.empty()) {
            return text;
        }
    }
    ComPtr<IAIMPString> text;
    return SUCCEEDED(list->GetValueAsObject(propertyId, IID_IAIMPString, &text)) && text ? FromAimpString(text.Get()) : std::wstring();
}

const wchar_t* OperationName(int operation) {
    static const wchar_t* names[] = { L"=", L"<>", L"between", L"<", L"<=", L">", L">=", L"contains",
        L"begins", L"ends", L"lastdays" };
    return operation >= 0 && operation < static_cast<int>(std::size(names)) ? names[operation] : L"?";
}

struct FieldCondition {
    Field field{Field::Unknown};
    std::wstring fieldName;
    int operation{AIMPML_FIELDFILTER_OPERATION_EQUALS};
    std::wstring value1;
    std::wstring value2;
    std::vector<std::wstring> anyOf; // IAIMPMLDataFieldFilterByArray
};

// A filter group as AIMP sends it: conditions and nested groups joined by AND or OR
// (another plugin may ask for Title OR Artist containing a word, for one).
struct ConditionGroup {
    int operation{AIMPML_FILTERGROUP_OPERATION_AND};
    std::vector<FieldCondition> conditions;
    std::vector<ConditionGroup> groups;
};

// What AIMP asks for: the tree node, the search string and the filter tree.
struct Query {
    std::wstring node;
    std::wstring search;
    ConditionGroup filter;
};

void CollectConditions(IAIMPMLDataFilterGroup* group, Query& query, ConditionGroup& into) {
    if (!group) {
        return;
    }
    if (FAILED(group->GetValueAsInt32(AIMPML_FILTERGROUP_OPERATION, &into.operation))) {
        into.operation = AIMPML_FILTERGROUP_OPERATION_AND;
    }
    const int count = group->GetChildCount();
    for (int i = 0; i < count; ++i) {
        ComPtr<IAIMPMLDataFilterGroup> child;
        if (SUCCEEDED(group->GetChild(i, IID_IAIMPMLDataFilterGroup, &child)) && child) {
            CollectConditions(child.Get(), query, into.groups.emplace_back());
            continue;
        }

        FieldCondition condition;
        ComPtr<IAIMPMLDataField> field;
        ComPtr<IAIMPMLDataFieldFilter> fieldFilter;
        ComPtr<IAIMPMLDataFieldFilterByArray> arrayFilter;
        if (SUCCEEDED(group->GetChild(i, IID_IAIMPMLDataFieldFilter, &fieldFilter)) && fieldFilter) {
            fieldFilter->GetValueAsObject(AIMPML_FIELDFILTER_FIELD, IID_IAIMPMLDataField, &field);
            fieldFilter->GetValueAsInt32(AIMPML_FIELDFILTER_OPERATION, &condition.operation);
            condition.value1 = ReadVariantProperty(fieldFilter.Get(), AIMPML_FIELDFILTER_VALUE1);
            condition.value2 = ReadVariantProperty(fieldFilter.Get(), AIMPML_FIELDFILTER_VALUE2);
        } else if (SUCCEEDED(group->GetChild(i, IID_IAIMPMLDataFieldFilterByArray, &arrayFilter)) && arrayFilter) {
            arrayFilter->GetValueAsObject(AIMPML_FIELDFILTERBYARRAY_FIELD, IID_IAIMPMLDataField, &field);
            Variant values[256];
            int valueCount = static_cast<int>(std::size(values));
            if (SUCCEEDED(arrayFilter->GetData(values, &valueCount))) {
                for (int v = 0; v < valueCount && v < static_cast<int>(std::size(values)); ++v) {
                    condition.anyOf.push_back(VariantToWString(values[v]));
                }
            }
            condition.operation = -1;
        } else {
            continue;
        }
        condition.fieldName = PropertyString(field.Get(), AIMPML_FIELD_PROPID_NAME);
        condition.field = FieldByName(condition.fieldName);

        if (condition.field == Field::Node) {
            query.node = condition.value1;
        } else if (condition.field != Field::Unknown) {
            into.conditions.push_back(std::move(condition));
        }
    }
}

std::wstring TrackFieldText(const TrackInfo& track, Field field) {
    switch (field) {
    case Field::Title: return track.title;
    case Field::Artist: return track.artist;
    case Field::Album: return track.album;
    case Field::AlbumArtist: return track.albumArtist;
    case Field::Genre: return track.genre;
    case Field::Year: return NumberOrEmpty(track.year);
    case Field::TrackNumber: return NumberOrEmpty(track.trackNumber);
    case Field::DiskNumber: return NumberOrEmpty(track.discNumber);
    case Field::Format: return Upper(track.suffix);
    default: return {};
    }
}

bool ContainsNoCase(const std::wstring& text, const std::wstring& part, bool atStart, bool atEnd) {
    if (part.size() > text.size()) {
        return false;
    }
    const size_t last = text.size() - part.size();
    for (size_t pos = atEnd ? last : 0; pos <= (atStart ? 0 : last); ++pos) {
        if (CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, text.c_str() + pos,
            static_cast<int>(part.size()), part.c_str(), static_cast<int>(part.size()), nullptr, nullptr, 0) == CSTR_EQUAL) {
            return true;
        }
    }
    return false;
}

bool Matches(const TrackInfo& track, const FieldCondition& condition) {
    const std::wstring text = TrackFieldText(track, condition.field);
    if (condition.operation < 0) {
        return std::any_of(condition.anyOf.begin(), condition.anyOf.end(), [&](const std::wstring& value) {
            return CompareText(text, value) == 0;
        });
    }
    const int order = CompareText(text, condition.value1);
    switch (condition.operation) {
    case AIMPML_FIELDFILTER_OPERATION_EQUALS: return order == 0;
    case AIMPML_FIELDFILTER_OPERATION_NOTEQUALS: return order != 0;
    case AIMPML_FIELDFILTER_OPERATION_LESSTHAN: return order < 0;
    case AIMPML_FIELDFILTER_OPERATION_LESSTHANOREQUALS: return order <= 0;
    case AIMPML_FIELDFILTER_OPERATION_GREATERTHAN: return order > 0;
    case AIMPML_FIELDFILTER_OPERATION_GREATERTHANOREQUALS: return order >= 0;
    case AIMPML_FIELDFILTER_OPERATION_BETWEEN: return order >= 0 && CompareText(text, condition.value2) <= 0;
    case AIMPML_FIELDFILTER_OPERATION_CONTAINS: return ContainsNoCase(text, condition.value1, false, false);
    case AIMPML_FIELDFILTER_OPERATION_BEGINSWITH: return ContainsNoCase(text, condition.value1, true, false);
    case AIMPML_FIELDFILTER_OPERATION_ENDSWITH: return ContainsNoCase(text, condition.value1, false, true);
    default: return true; // unknown operation: do not hide anything
    }
}

// An empty group, or one made only of fields this library does not have, hides nothing.
bool Matches(const TrackInfo& track, const ConditionGroup& group) {
    if (group.conditions.empty() && group.groups.empty()) {
        return true;
    }
    const bool any = group.operation == AIMPML_FILTERGROUP_OPERATION_OR || group.operation == AIMPML_FILTERGROUP_OPERATION_NOTOR;
    const auto test = [&](const auto& item) { return Matches(track, item); };
    const bool result = any
        ? std::ranges::any_of(group.conditions, test) || std::ranges::any_of(group.groups, test)
        : std::ranges::all_of(group.conditions, test) && std::ranges::all_of(group.groups, test);
    return group.operation == AIMPML_FILTERGROUP_OPERATION_NOTOR || group.operation == AIMPML_FILTERGROUP_OPERATION_NOTAND
        ? !result : result;
}

std::wstring DescribeGroup(const ConditionGroup& group) {
    static const wchar_t* names[] = { L" or ", L" and ", L" nor ", L" nand " };
    const int op = group.operation >= 0 && group.operation < 4 ? group.operation : AIMPML_FILTERGROUP_OPERATION_AND;
    std::wstring text;
    for (const auto& condition : group.conditions) {
        text += (text.empty() ? L"" : names[op]) + condition.fieldName + L" ";
        if (condition.operation < 0) {
            text += L"in(" + std::to_wstring(condition.anyOf.size()) + L")";
        } else {
            text += std::wstring(OperationName(condition.operation)) + L" '" + condition.value1 + L"'";
        }
    }
    for (const auto& child : group.groups) {
        text += (text.empty() ? L"" : names[op]) + (L"(" + DescribeGroup(child) + L")");
    }
    return text;
}

std::wstring DescribeQuery(const Query& query) {
    return L"node='" + query.node + L"', search='" + query.search + L"', filter=" + DescribeGroup(query.filter);
}

const wchar_t* RootCaption(const std::wstring& token) {
    if (token == NodeToken::Artists) return Tr(L"Artists", L"Исполнители", L"艺术家");
    if (token == NodeToken::Albums) return Tr(L"Albums", L"Альбомы", L"专辑");
    if (token == NodeToken::Recent) return Tr(L"Recently added", L"Недавно добавленные", L"最近添加");
    if (token == NodeToken::Genres) return Tr(L"Genres", L"Жанры", L"流派");
    if (token == NodeToken::Playlists) return Tr(L"Playlists", L"Плейлисты", L"播放列表");
    if (token == NodeToken::Starred) return Tr(L"Favorites", L"Избранное", L"收藏");
    if (token == NodeToken::Tracks) return Tr(L"All tracks", L"Все треки", L"全部曲目");
    return L"";
}

// Table rows. Keeps the index snapshot alive for as long as AIMP reads from it.
class TrackSelection final : public ComObject<IAIMPMLDataProviderSelection> {
public:
    TrackSelection(LibraryIndexPtr index, std::shared_ptr<SubsonicClient> client,
        std::vector<Field> fields, std::vector<const TrackInfo*> rows)
        : ComObject(IID_IAIMPMLDataProviderSelection), index_(std::move(index)), client_(std::move(client)),
          fields_(std::move(fields)), rows_(std::move(rows)) {
    }

    DOUBLE WINAPI GetValueAsFloat(int FieldIndex) override try {
        switch (FieldAt(FieldIndex)) {
        case Field::Duration: return Row().durationSeconds;
        case Field::Added: return IsoToOleDate(Row().created);
        default: return static_cast<DOUBLE>(GetValueAsInt64(FieldIndex));
        }
    } catch (...) {
        LogCurrentException("TrackSelection::GetValueAsFloat");
        return 0;
    }

    int WINAPI GetValueAsInt32(int FieldIndex) override {
        return static_cast<int>(GetValueAsInt64(FieldIndex));
    }

    INT64 WINAPI GetValueAsInt64(int FieldIndex) override {
        const TrackInfo& track = Row();
        switch (FieldAt(FieldIndex)) {
        case Field::FileSize: return track.size;
        case Field::Duration: return track.durationSeconds;
        case Field::Year: return track.year;
        case Field::UserMark: return track.rating;
        case Field::Bitrate: return track.bitRate;
        case Field::TrackNumber: return track.trackNumber;
        case Field::DiskNumber: return track.discNumber;
        default: return 0;
        }
    }

    TChar* WINAPI GetValueAsString(int FieldIndex, int* Length) override try {
        const TrackInfo& track = Row();
        const Field field = FieldAt(FieldIndex);
        switch (field) {
        case Field::Id:
            // A playlist may list a track twice, but AIMP needs unique row ids.
            buffer_ = track.id + L"#" + std::to_wstring(row_);
            break;
        case Field::FileName:
            buffer_ = client_ ? client_->BuildStreamUrl(track.id) : std::wstring();
            break;
        case Field::Duration: buffer_ = NumberOrEmpty(track.durationSeconds); break;
        case Field::FileSize: buffer_ = track.size > 0 ? std::to_wstring(track.size) : std::wstring(); break;
        case Field::UserMark: buffer_ = NumberOrEmpty(track.rating); break;
        case Field::Bitrate: buffer_ = NumberOrEmpty(track.bitRate); break;
        default: buffer_ = TrackFieldText(track, field); break;
        }
        if (Length) {
            *Length = static_cast<int>(buffer_.size());
        }
        return buffer_.data();
    } catch (...) {
        LogCurrentException("TrackSelection::GetValueAsString");
        buffer_.clear();
        if (Length) {
            *Length = 0;
        }
        return buffer_.data();
    }

    BOOL WINAPI NextRow() override { return NextRowOf(row_, rows_.size()); }

private:
    const TrackInfo& Row() const { return *rows_[row_]; }
    Field FieldAt(int index) const {
        return index >= 0 && static_cast<size_t>(index) < fields_.size() ? fields_[index] : Field::Unknown;
    }

    LibraryIndexPtr index_;
    std::shared_ptr<SubsonicClient> client_;
    std::vector<Field> fields_;
    std::vector<const TrackInfo*> rows_; // never empty
    size_t row_{0};
    std::wstring buffer_;
};

// Distinct values of one field, for AIMP's column filter drop-downs.
class ValueSelection final : public ComObject<IAIMPMLDataProviderSelection> {
public:
    explicit ValueSelection(std::vector<std::wstring> values)
        : ComObject(IID_IAIMPMLDataProviderSelection), values_(std::move(values)) {}

    DOUBLE WINAPI GetValueAsFloat(int) override { return _wtof(values_[row_].c_str()); }
    int WINAPI GetValueAsInt32(int) override { return _wtoi(values_[row_].c_str()); }
    INT64 WINAPI GetValueAsInt64(int) override { return _wtoi64(values_[row_].c_str()); }
    TChar* WINAPI GetValueAsString(int, int* Length) override {
        if (Length) {
            *Length = static_cast<int>(values_[row_].size());
        }
        return values_[row_].data();
    }
    BOOL WINAPI NextRow() override { return NextRowOf(row_, values_.size()); }

private:
    std::vector<std::wstring> values_; // never empty
    size_t row_{0};
};

class TreeSelection final : public ComObject<IAIMPMLGroupingTreeDataProviderSelection> {
public:
    TreeSelection(IAIMPCore* core, std::vector<LibraryNode> nodes)
        : ComObject(IID_IAIMPMLGroupingTreeDataProviderSelection), core_(core), nodes_(std::move(nodes)) {}

    HRESULT WINAPI GetDisplayValue(IAIMPString** S) override try {
        if (!S) {
            return E_POINTER;
        }
        const LibraryNode& node = nodes_[row_];
        *S = MakeAimpString(core_.Get(), node.caption.empty() ? RootCaption(node.token) : node.caption).Detach();
        return *S ? S_OK : E_FAIL;
    } catch (...) {
        LogCurrentException("TreeSelection::GetDisplayValue");
        return E_FAIL;
    }

    DWORD WINAPI GetFlags() override {
        // Standalone: the node's own value is the whole filter, parents add nothing.
        return AIMPML_GROUPINGTREENODE_FLAG_STANDALONE |
            (nodes_[row_].hasChildren ? AIMPML_GROUPINGTREENODE_FLAG_HASCHILDREN : 0);
    }

    HRESULT WINAPI GetImageIndex(int* Index) override {
        if (!Index) {
            return E_POINTER;
        }
        *Index = static_cast<int>(nodes_[row_].image);
        return S_OK;
    }

    HRESULT WINAPI GetValue(IAIMPString** FieldName, VARIANT* Value) override try {
        if (!FieldName || !Value) {
            return E_POINTER;
        }
        *FieldName = MakeAimpString(core_.Get(), kFieldNode).Detach();
        VariantInit(Value);
        Value->vt = VT_BSTR;
        Value->bstrVal = SysAllocString(nodes_[row_].token.c_str());
        return *FieldName && Value->bstrVal ? S_OK : E_OUTOFMEMORY;
    } catch (...) {
        LogCurrentException("TreeSelection::GetValue");
        return E_FAIL;
    }

    BOOL WINAPI NextRow() override { return NextRowOf(row_, nodes_.size()); }

private:
    ComPtr<IAIMPCore> core_;
    std::vector<LibraryNode> nodes_; // never empty
    size_t row_{0};
};

// The deepest selected node: AIMP lists the selection from the node up to the root.
std::wstring SelectedNode(IAIMPMLGroupingTreeSelection* selection) {
    ComPtr<IAIMPString> fieldName;
    Variant value;
    return selection && selection->GetCount() > 0 && SUCCEEDED(selection->GetValue(0, &fieldName, &value))
        ? VariantToWString(value) : std::wstring();
}

} // namespace

SubsonicMusicLibraryStorage::SubsonicMusicLibraryStorage(IAIMPCore* core, LibraryStore* store, SubsonicAlbumArtProvider* covers)
    : core_(core), store_(store), covers_(covers) {
}

void SubsonicMusicLibraryStorage::SetClient(std::shared_ptr<SubsonicClient> client) {
    std::lock_guard lock(mutex_);
    client_ = std::move(client);
}

std::shared_ptr<SubsonicClient> SubsonicMusicLibraryStorage::Client() const {
    std::lock_guard lock(mutex_);
    return client_;
}

void SubsonicMusicLibraryStorage::SetRefreshing(bool refreshing) {
    std::lock_guard lock(mutex_);
    refreshing_ = refreshing;
}

void SubsonicMusicLibraryStorage::NotifyChanged() {
    if (manager_) {
        manager_->Changed();
    }
}

void SubsonicMusicLibraryStorage::SelectBuiltInTree() {
    const auto service = As<IAIMPServiceMusicLibrary>(core_.Get(), IID_IAIMPServiceMusicLibrary);
    const auto storageId = MakeAimpString(core_.Get(), kStorageId);
    ComPtr<IAIMPMLDataStorage> storage;
    if (!service || !storageId || FAILED(service->GetStorageByID(storageId.Get(), IID_IAIMPMLDataStorage, &storage)) || !storage) {
        return;
    }
    int removed = 0;
    if (const auto presets = As<IAIMPMLGroupingPresets>(storage.Get(), IID_IAIMPMLGroupingPresets)) {
        for (int i = presets->GetCount() - 1; i >= 0; --i) {
            ComPtr<IAIMPMLGroupingPreset> preset;
            if (FAILED(presets->Get(i, IID_IAIMPMLGroupingPreset, &preset)) || !preset) {
                continue;
            }
            // AIMP 5 returns an empty id even for our built-in preset: deleting it removes the
            // built-in tree and AIMP 5 then crashes saving the storage config on exit.
            const auto id = PropertyString(preset.Get(), AIMPML_GROUPINGPRESET_PROPID_ID);
            if (!id.empty() && id != kGroupingPresetId && SUCCEEDED(presets->Delete(i))) {
                ++removed;
            }
        }
    }
    if (removed > 0) {
        LogInfo(L"Removed " + std::to_wstring(removed) + L" grouping(s) saved by an older plugin version.");
    }
}

HRESULT WINAPI SubsonicMusicLibraryStorage::QueryInterface(REFIID riid, void** ppvObject) {
    if (!ppvObject) {
        return E_POINTER;
    }
    if (riid == IID_IUnknown || riid == IID_IAIMPPropertyList || riid == IID_IAIMPMLExtensionDataStorage) {
        *ppvObject = static_cast<IAIMPMLExtensionDataStorage*>(this);
    } else if (riid == IID_IAIMPMLDataProvider) {
        *ppvObject = static_cast<IAIMPMLDataProvider*>(this);
    } else if (riid == IID_IAIMPMLGroupingTreeDataProvider) {
        *ppvObject = static_cast<IAIMPMLGroupingTreeDataProvider*>(this);
    } else if (riid == IID_IAIMPMLAlbumArtProvider2) {
        *ppvObject = static_cast<IAIMPMLAlbumArtProvider2*>(this);
    } else {
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

HRESULT WINAPI SubsonicMusicLibraryStorage::GetValueAsInt32(int PropertyID, int* Value) try {
    if (!Value) {
        return E_POINTER;
    }
    if (PropertyID == AIMPML_DATASTORAGE_PROPID_CAPABILITIES) {
        // FILTERING: the node, column filters and search are applied here, not by AIMP.
        // No GROUPINGPRESETS: the tree is fixed, user-defined groupings make no sense for it.
        *Value = AIMPML_DATASTORAGE_CAP_FILTERING | AIMPML_DATASTORAGE_CAP_NOBOOKMARKS;
        return S_OK;
    }
    return E_INVALIDARG;
} catch (...) {
    LogCurrentException("SubsonicMusicLibraryStorage::GetValueAsInt32");
    return E_FAIL;
}

HRESULT WINAPI SubsonicMusicLibraryStorage::GetValueAsObject(int PropertyID, REFIID IID, void** Value) try {
    if (!Value) {
        return E_POINTER;
    }
    *Value = nullptr;
    if (IID != IID_IAIMPString) {
        return E_INVALIDARG;
    }
    switch (PropertyID) {
    case AIMPML_DATASTORAGE_PROPID_ID: *Value = MakeAimpString(core_.Get(), kStorageId).Detach(); break;
    case AIMPML_DATASTORAGE_PROPID_CAPTION: *Value = MakeAimpString(core_.Get(), kStorageCaption).Detach(); break;
    case AIMPML_DATASTORAGE_PROPID_GROUPINGPRESET: *Value = MakeAimpString(core_.Get(), kGroupingPresetId).Detach(); break;
    default: return E_INVALIDARG;
    }
    return *Value ? S_OK : E_FAIL;
} catch (...) {
    LogCurrentException("SubsonicMusicLibraryStorage::GetValueAsObject");
    return E_FAIL;
}

void WINAPI SubsonicMusicLibraryStorage::Finalize() {
    manager_.Reset();
}

void WINAPI SubsonicMusicLibraryStorage::Initialize(IAIMPMLDataStorageManager* Manager) try {
    manager_ = Manager;
} catch (...) {
    LogCurrentException("SubsonicMusicLibraryStorage::Initialize");
}

ComPtr<IAIMPMLDataField> SubsonicMusicLibraryStorage::CreateField(const wchar_t* name, int type, int flags) {
    auto field = Create<IAIMPMLDataField>(core_.Get(), IID_IAIMPMLDataField);
    if (field) {
        field->SetValueAsInt32(AIMPML_FIELD_PROPID_TYPE, type);
        field->SetValueAsInt32(AIMPML_FIELD_PROPID_FLAGS, flags);
        SetPropertyString(core_.Get(), field.Get(), AIMPML_FIELD_PROPID_NAME, name);
    }
    return field;
}

HRESULT WINAPI SubsonicMusicLibraryStorage::GetFields(int Schema, IAIMPObjectList** List) try {
    if (!List) {
        return E_POINTER;
    }
    *List = nullptr;
    auto list = Create<IAIMPObjectList>(core_.Get(), IID_IAIMPObjectList);
    if (!list) {
        return E_FAIL;
    }
    auto addNames = [&](std::initializer_list<const wchar_t*> names) {
        for (const wchar_t* name : names) {
            if (const auto value = MakeAimpString(core_.Get(), name)) {
                list->Add(value.Get());
            }
        }
    };

    switch (Schema) {
    case AIMPML_FIELDS_SCHEMA_ALL:
        for (const auto& def : kFields) {
            if (const auto field = CreateField(def.name, def.type, def.flags)) {
                list->Add(field.Get());
            }
        }
        break;
    case AIMPML_FIELDS_SCHEMA_TABLE_VIEW_DEFAULT:
        addNames({ L"TrackNumber", L"Title", L"Artist", L"Album", AIMPML_RESERVED_FIELD_DURATION, L"Year", L"Genre", L"FileFormat" });
        break;
    case AIMPML_FIELDS_SCHEMA_TABLE_VIEW_GROUPDETAILS:
    case AIMPML_FIELDS_SCHEMA_TABLE_VIEW_ALBUMTHUMBNAILS:
        addNames({ L"TrackNumber", L"Title", L"Artist", AIMPML_RESERVED_FIELD_DURATION });
        break;
    case AIMPML_FIELDS_SCHEMA_TABLE_GROUPBY:
        addNames({ L"AlbumArtist", L"Album" });
        break;
    case AIMPML_FIELDS_SCHEMA_TABLE_GROUPDETAILS:
        addNames({ L"AlbumArtist", L"Album", L"Year" });
        break;
    default:
        break;
    }
    *List = list.Detach();
    return S_OK;
} catch (...) {
    LogCurrentException("SubsonicMusicLibraryStorage::GetFields");
    return E_FAIL;
}

HRESULT WINAPI SubsonicMusicLibraryStorage::Get(IAIMPObjectList* Fields, VarValue* Values, IAIMPAlbumArtRequest* Request,
    IAIMPImageContainer** Image) try {
    if (!Fields || !Values || !Image) {
        return E_POINTER;
    }
    *Image = nullptr;
    // AIMP passes the required fields of the first row of a group; the file name carries the song id.
    for (int i = 0; i < Fields->GetCount(); ++i) {
        ComPtr<IAIMPString> name;
        if (SUCCEEDED(Fields->GetObject(i, IID_IAIMPString, &name)) && FromAimpString(name.Get()) == AIMPML_RESERVED_FIELD_FILENAME) {
            return covers_->GetForSong(PlaylistBridge::ExtractSubsonicSongId(VariantToWString(Values[i])), Request, Image);
        }
    }
    return E_FAIL;
} catch (...) {
    LogCurrentException("SubsonicMusicLibraryStorage::Get");
    return E_FAIL;
}

HRESULT WINAPI SubsonicMusicLibraryStorage::GetGroupingPresets(int Schema, IAIMPMLGroupingPresets* Presets) try {
    if (!Presets) {
        return E_POINTER;
    }
    // Built-in only. 1.0.0 also answered the DEFAULT schema, which made AIMP store a second,
    // user-editable copy of the preset and show two "Subsonic" entries.
    if (Schema != AIMPML_GROUPINGPRESETS_SCHEMA_BUILTIN) {
        return S_OK;
    }
    const auto id = MakeAimpString(core_.Get(), kGroupingPresetId);
    const auto name = MakeAimpString(core_.Get(), kStorageCaption);
    ComPtr<IAIMPMLGroupingPreset> preset;
    return id && name
        ? Presets->Add(id.Get(), name.Get(), 0, static_cast<IAIMPMLGroupingTreeDataProvider*>(this), &preset)
        : E_OUTOFMEMORY;
} catch (...) {
    LogCurrentException("SubsonicMusicLibraryStorage::GetGroupingPresets");
    return E_FAIL;
}

HRESULT WINAPI SubsonicMusicLibraryStorage::GetData(IAIMPObjectList* Fields, IAIMPMLDataFilter* Filter, IUnknown** Data) try {
    if (!Fields || !Data) {
        return E_POINTER;
    }
    *Data = nullptr;
    const ULONGLONG started = GetTickCount64();

    std::vector<Field> fields;
    for (int i = 0; i < Fields->GetCount(); ++i) {
        ComPtr<IAIMPString> name;
        fields.push_back(SUCCEEDED(Fields->GetObject(i, IID_IAIMPString, &name)) && name
            ? FieldByName(FromAimpString(name.Get())) : Field::Unknown);
    }

    Query query;
    query.search = ReadVariantProperty(Filter, AIMPML_FILTER_SEARCHSTRING);
    CollectConditions(Filter, query, query.filter);

    const LibraryIndexPtr index = store_->Get();
    const std::shared_ptr<SubsonicClient> client = Client();

    // With nothing selected the table shows the whole library, so search works everywhere.
    auto rows = index->Search(index->NodeTracks(query.node.empty() ? NodeToken::Tracks : query.node), query.search);
    std::erase_if(rows, [&](const TrackInfo* track) { return !Matches(*track, query.filter); });

    const size_t rowCount = rows.size();
    const bool distinctValues = fields.size() == 1 && fields[0] != Field::Id && fields[0] != Field::FileName;
    IUnknown* result = nullptr;
    if (rows.empty()) {
        // AIMP shows a returned string in place of the table.
        const wchar_t* hint;
        {
            std::lock_guard lock(mutex_);
            hint = !index->tracks.empty() ? Tr(L"Nothing found", L"Ничего не найдено", L"未找到内容")
                : !client_ ? Tr(L"Set up the server in Options \x2192 Plugins \x2192 Subsonic",
                    L"Укажите сервер в настройках: Плагины \x2192 Subsonic", L"请在 选项 \x2192 插件 \x2192 Subsonic 中配置服务器")
                : refreshing_ ? Tr(L"Loading the library\x2026", L"Загрузка медиатеки\x2026", L"正在加载音乐库\x2026")
                : Tr(L"The library is empty or the server is unreachable",
                    L"Медиатека пуста или сервер недоступен", L"音乐库为空或无法连接服务器");
        }
        result = MakeAimpString(core_.Get(), hint).Detach();
    } else if (distinctValues) {
        // First seen first among values that differ only in case, so the list never reshuffles.
        std::vector<std::wstring> values;
        std::unordered_set<std::wstring> seen;
        for (const TrackInfo* track : rows) {
            if (std::wstring value = TrackFieldText(*track, fields[0]); seen.insert(value).second) {
                values.push_back(std::move(value));
            }
        }
        std::ranges::stable_sort(values, [](const std::wstring& a, const std::wstring& b) { return CompareText(a, b) < 0; });
        result = static_cast<IAIMPMLDataProviderSelection*>(new ValueSelection(std::move(values)));
    } else {
        result = static_cast<IAIMPMLDataProviderSelection*>(new TrackSelection(index, client, fields, std::move(rows)));
    }

    if (IsDebugLoggingEnabled()) {
        LogInfo(L"ML table: " + DescribeQuery(query) + L", fields=" + std::to_wstring(fields.size()) +
            (distinctValues ? L" (distinct)" : L"") + L", rows=" + std::to_wstring(rowCount) +
            L", ms=" + std::to_wstring(GetTickCount64() - started));
    }
    *Data = result;
    return result ? S_OK : E_OUTOFMEMORY;
} catch (...) {
    LogCurrentException("SubsonicMusicLibraryStorage::GetData");
    return E_FAIL;
}

HRESULT WINAPI SubsonicMusicLibraryStorage::AppendFilter(IAIMPMLDataFilterGroup* Filter, IAIMPMLGroupingTreeSelection* Selection) try {
    if (!Filter) {
        return E_POINTER;
    }
    const std::wstring node = SelectedNode(Selection);
    if (node.empty()) {
        return S_OK;
    }
    const FieldDef& def = kFields[std::size(kFields) - 1];
    const auto field = CreateField(def.name, def.type, def.flags);
    if (!field) {
        return E_FAIL;
    }
    const Variant value(node);
    ComPtr<IAIMPMLDataFieldFilter> added;
    return Filter->Add(field.Get(), value, VARIANT{}, AIMPML_FIELDFILTER_OPERATION_EQUALS, &added);
} catch (...) {
    LogCurrentException("SubsonicMusicLibraryStorage::AppendFilter");
    return E_FAIL;
}

DWORD WINAPI SubsonicMusicLibraryStorage::GetCapabilities() {
    return AIMPML_GROUPINGTREEDATAPROVIDER_CAP_HIDEALLDATA | AIMPML_GROUPINGTREEDATAPROVIDER_CAP_DONTSORT;
}

HRESULT WINAPI SubsonicMusicLibraryStorage::GetData(IAIMPMLGroupingTreeSelection* Selection, IAIMPMLGroupingTreeDataProviderSelection** Data) try {
    if (!Data) {
        return E_POINTER;
    }
    *Data = nullptr;
    const std::wstring parent = SelectedNode(Selection);
    auto nodes = store_->Get()->ChildNodes(parent);
    if (IsDebugLoggingEnabled()) {
        LogInfo(L"ML tree: parent='" + parent + L"', depth=" + std::to_wstring(Selection ? Selection->GetCount() : 0) +
            L", children=" + std::to_wstring(nodes.size()));
    }
    if (nodes.empty()) {
        return E_FAIL;
    }
    *Data = new TreeSelection(core_.Get(), std::move(nodes));
    return S_OK;
} catch (...) {
    LogCurrentException("SubsonicMusicLibraryStorage::GetData");
    return E_FAIL;
}

HRESULT WINAPI SubsonicMusicLibraryStorage::GetFieldForAlphabeticIndex(IAIMPString** FieldName) try {
    if (FieldName) {
        *FieldName = nullptr;
    }
    return E_NOTIMPL; // the tree is not an alphabetical list
} catch (...) {
    LogCurrentException("SubsonicMusicLibraryStorage::GetFieldForAlphabeticIndex");
    return E_FAIL;
}
