#include "gd/gd_model.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <array>
#include <stdexcept>

#include "gd/seh.hpp"

using namespace geode::prelude;

namespace ltl::gd {

namespace {

using ltl::rec::Handle;

[[noreturn]] void faulted(const char* what) {
	throw std::runtime_error(std::string("hardware fault while reading the editor: ") + what);
}

// What the recorder calls "identity": the game's own per-object id. Used identically everywhere below.
std::uint64_t identityFrom(GameObject* obj) {
	return static_cast<std::uint64_t>(static_cast<std::uint32_t>(obj->m_uniqueID));
}

struct Entry {
	Handle handle;
	std::uint64_t identity;
};

// ---- copying a slice of a CCArray under the fault guard ----------------------------------------------
// The callback of forEachObject() is mod code with C++ objects, so it is never called from inside the
// guarded region: the guarded function only copies plain numbers into a buffer, the loop that calls the
// recorder runs outside of it.
struct ChunkContext {
	CCArray* array;
	unsigned first;
	Entry* out;
	unsigned capacity;
	unsigned produced;
	unsigned total;
};

void copyChunk(void* p) {
	auto* c = static_cast<ChunkContext*>(p);
	c->produced = 0;
	c->total = 0;
	if (!c->array) return;
	ccArray* data = c->array->data;
	if (!data) return;
	c->total = data->num;
	if (c->first >= data->num) return;
	const unsigned end = (std::min)(data->num, c->first + c->capacity);
	for (unsigned i = c->first; i < end; ++i) {
		auto* obj = static_cast<GameObject*>(data->arr[i]);
		if (!obj) continue;
		c->out[c->produced++] = Entry{reinterpret_cast<Handle>(obj), identityFrom(obj)};
	}
}

void forEachInArray(CCArray* array, ltl::FunctionRef<void(Handle, std::uint64_t)> f) {
	if (!array) return;
	std::array<Entry, 1024> buffer;
	unsigned first = 0;
	for (;;) {
		ChunkContext c{array, first, buffer.data(), static_cast<unsigned>(buffer.size()), 0, 0};
		if (!callFaultGuarded(&copyChunk, &c)) faulted("object list");
		for (unsigned i = 0; i < c.produced; ++i) f(buffer[i].handle, buffer[i].identity);
		first += static_cast<unsigned>(buffer.size());
		if (first >= c.total) break;
	}
}

// ---- the selection --------------------------------------------------------------------------------
struct SelectionContext {
	EditorUI* ui;
	CCArray* result;
};

void callGetSelected(void* p) {
	auto* c = static_cast<SelectionContext*>(p);
	c->result = c->ui->getSelectedObjects();
}

CCArray* selectedArray(EditorUI* ui) {
	if (!ui) return nullptr;
	SelectionContext c{ui, nullptr};
	if (!callFaultGuarded(&callGetSelected, &c)) faulted("selection");
	return c.result;
}

struct CountContext {
	CCArray* array;
	std::size_t count;
};

void callCount(void* p) {
	auto* c = static_cast<CountContext*>(p);
	c->count = c->array ? c->array->count() : 0;
}

// ---- one object -----------------------------------------------------------------------------------
struct IdentityContext {
	GameObject* object;
	std::uint64_t identity;
};

void callIdentity(void* p) {
	auto* c = static_cast<IdentityContext*>(p);
	c->identity = identityFrom(c->object);
}

struct SaveStringContext {
	GameObject* object;
	GJBaseGameLayer* layer;
	std::string* out;
};

void callSaveString(void* p) {
	auto* c = static_cast<SaveStringContext*>(p);
	*c->out = c->object->getSaveString(c->layer);
}

struct SettingsContext {
	LevelSettingsObject* settings;
	std::string* out;
};

void callSettings(void* p) {
	auto* c = static_cast<SettingsContext*>(p);
	*c->out = c->settings->getSaveString();
}

// ---- the undo / redo stack ----------------------------------------------------------------------------
// An UndoObject refers to the objects it will restore in one of three ways (2.2091 bindings, inline/UndoObject.cpp):
//   m_objects = the live objects (Delete / New / Paste ...), m_objects = GameObjectCopy entries that each hold the
//   live object in m_object (transform undo), or m_objectCopy = one GameObjectCopy (single-object undo).
// The entry's own flag for the second case is not trusted: for every element BOTH readings are emitted
// (the element itself, and element->m_object read as a GameObjectCopy). A wrong reading yields a number that is
// not in the editor's list, which the recorder ignores.
constexpr unsigned kUndoChunk = 512;

struct UndoChunkContext {
	CCArray* stack;
	unsigned first;
	Handle* out;       // room for 1 + 2 * kUndoChunk handles
	unsigned produced;
	unsigned total;    // elements of UndoObject::m_objects
	bool single;       // also emit m_objectCopy->m_object (first call only)
};

void copyUndoChunk(void* p) {
	auto* c = static_cast<UndoChunkContext*>(p);
	c->produced = 0;
	c->total = 0;
	if (!c->stack || c->stack->count() == 0) return;
	auto* undo = static_cast<UndoObject*>(c->stack->lastObject());
	if (!undo) return;
	if (c->single && undo->m_objectCopy && undo->m_objectCopy->m_object)
		c->out[c->produced++] = reinterpret_cast<Handle>(undo->m_objectCopy->m_object);
	CCArray* array = undo->m_objects;
	if (!array || !array->data) return;
	ccArray* data = array->data;
	c->total = data->num;
	if (c->first >= data->num) return;
	const unsigned end = (std::min)(data->num, c->first + kUndoChunk);
	for (unsigned i = c->first; i < end; ++i) {
		CCObject* element = data->arr[i];
		if (!element) continue;
		c->out[c->produced++] = reinterpret_cast<Handle>(static_cast<GameObject*>(element));
		auto* copy = static_cast<GameObjectCopy*>(element);
		if (copy->m_object) c->out[c->produced++] = reinterpret_cast<Handle>(copy->m_object);
	}
}

// ---- the level and the level list -----------------------------------------------------------------------
// What the mod knows about a level: its name and GJGameLevel::m_autoBackupID (the game's "k126"; the bindings call it
// the editor level id, its exact behaviour is NOT verified - so the matching treats it as one optional signal and
// clearSharedIds() drops it whenever two levels carry the same one). The creation stamp stays empty: the bindings
// offer no field that is known to hold when a local level was made. The online level id is never read.
struct LevelsContext {
	GJGameLevel* open;
	ltl::LevelInfo* openOut;
	std::vector<ltl::LevelInfo>* others;
};

void readLevelsFn(void* p) {
	auto* c = static_cast<LevelsContext*>(p);
	if (c->open) {
		c->openOut->name = c->open->m_levelName;
		c->openOut->localId = c->open->m_autoBackupID;
	}
	LocalLevelManager* manager = LocalLevelManager::sharedState();
	if (!manager) return;
	CCArray* list = manager->m_localLevels;
	if (!list || !list->data) return;
	ccArray* data = list->data;
	const unsigned count = data->num;
	c->others->reserve((std::min)(count, 4096u));
	for (unsigned i = 0; i < count; ++i) {
		auto* level = static_cast<GJGameLevel*>(data->arr[i]);
		if (!level || level == c->open) continue;
		ltl::LevelInfo info;
		info.name = level->m_levelName;
		info.localId = level->m_autoBackupID;
		c->others->push_back(std::move(info));
	}
}

} // namespace

void GdEditorModel::forEachUndoCandidate(bool redo, ltl::FunctionRef<void(Handle)> f) {
	if (!layer_) return;
	CCArray* stack = redo ? layer_->m_redoObjects : layer_->m_undoObjects;
	std::array<Handle, 1 + 2 * kUndoChunk> buffer;
	unsigned first = 0;
	bool single = true;
	for (;;) {
		UndoChunkContext c{stack, first, buffer.data(), 0, 0, single};
		if (!callFaultGuarded(&copyUndoChunk, &c)) faulted("undo stack");
		for (unsigned i = 0; i < c.produced; ++i) f(buffer[i]);
		single = false;
		first += kUndoChunk;
		if (first >= c.total) break;
	}
}

void GdEditorModel::forEachObject(ltl::FunctionRef<void(Handle, std::uint64_t)> f) {
	if (!layer_) return;
	forEachInArray(layer_->m_objects, f);
}

std::size_t GdEditorModel::objectCount() {
	if (!layer_) return 0;
	CountContext c{layer_->m_objects, 0};
	if (!callFaultGuarded(&callCount, &c)) faulted("object count");
	return c.count;
}

void GdEditorModel::forEachSelected(ltl::FunctionRef<void(Handle, std::uint64_t)> f) {
	forEachInArray(selectedArray(ui_), f);
}

std::size_t GdEditorModel::selectedCount() {
	CountContext c{selectedArray(ui_), 0};
	if (!callFaultGuarded(&callCount, &c)) faulted("selection size");
	return c.count;
}

std::uint64_t GdEditorModel::identityOf(Handle h) {
	IdentityContext c{reinterpret_cast<GameObject*>(h), 0};
	if (!c.object) return 0;
	if (!callFaultGuarded(&callIdentity, &c)) faulted("object identity");
	return c.identity;
}

bool GdEditorModel::readObject(Handle h, std::string& saveString) {
	if (!layer_) return false;
	auto* object = reinterpret_cast<GameObject*>(h);
	if (!object) return false;
	SaveStringContext c{object, layer_, &saveString};
	if (!callFaultGuarded(&callSaveString, &c)) faulted("object save string");
	return true;
}

bool GdEditorModel::readSettings(std::string& settingsString) {
	if (!layer_ || !layer_->m_levelSettings) return false;
	SettingsContext c{layer_->m_levelSettings, &settingsString};
	if (!callFaultGuarded(&callSettings, &c)) faulted("level settings");
	return true;
}

namespace {
// Reads the open level and the list once and applies the shared-id rule to both, so levelInfo() and otherLevels()
// agree about which ids count.
std::size_t readLevels(LevelEditorLayer* layer, ltl::LevelInfo& open, std::vector<ltl::LevelInfo>& others) {
	LevelsContext c{layer ? layer->m_level : nullptr, &open, &others};
	if (!callFaultGuarded(&readLevelsFn, &c)) faulted("level list");
	return ltl::clearSharedIds(open, others);
}
} // namespace

ltl::LevelInfo GdEditorModel::levelInfo() {
	ltl::LevelInfo open;
	std::vector<ltl::LevelInfo> others;
	sharedIdsCleared_ = readLevels(layer_, open, others);
	return open;
}

std::vector<ltl::LevelInfo> GdEditorModel::otherLevels() {
	ltl::LevelInfo open;
	std::vector<ltl::LevelInfo> others;
	sharedIdsCleared_ = readLevels(layer_, open, others);
	return others;
}

} // namespace ltl::gd
