#pragma once

#include "nagram/chats/options.h"
#include "nagram/core/options.h"
#include "nagram/ngs/folders.h"

#include "data/data_types.h"

#include <QtCore/QByteArray>
#include <QtCore/QVector>

#include <optional>

namespace Data {
struct ChatFilter;
} // namespace Data

namespace Main {
class Session;
} // namespace Main

namespace Nagram::Chats {

inline const auto kFoldersSnapshot = Option<QByteArray>{
	"nagram.foldersSnapshot", Scope::Account, QByteArray(),
	Category::Chats, "lng_nagram_folders_snapshot",
	static_cast<unsigned>(Flag::Hidden),
	[](const QByteArray &value) {
		return value.isEmpty()
			|| Ngs::FolderSnapshot::Parse(value).has_value();
	} };

inline constexpr auto kNagramFolders = Option<bool>{
	"nagram.nagramFolders", Scope::Device, true,
	Category::Chats, "lng_nagram_folders_option" };

inline constexpr auto kShowOnlyNagramFolders = Option<bool>{
	"nagram.showOnlyNagramFolders", Scope::Device, false,
	Category::Chats, "lng_nagram_show_only_nagram_folders",
	kRefreshDialogList };

void RegisterLocalFolderOptions(Registry &registry);

// Android NagramFolders.LOCAL_ID_BASE = 1000000.
[[nodiscard]] bool IsLocalFolder(FilterId id);
[[nodiscard]] bool CreatesLocalFolders();
[[nodiscard]] bool OnlyLocalFolders();

enum class SnapshotStatus {
	Absent,
	Valid,
	Invalid,
};

struct SnapshotRead {
	SnapshotStatus status = SnapshotStatus::Absent;
	std::optional<Ngs::FolderSnapshot> snapshot;
	QByteArray raw;
};

[[nodiscard]] SnapshotRead ReadSnapshot(not_null<Main::Session*> session);
[[nodiscard]] QByteArray RawSnapshot(not_null<Main::Session*> session);
[[nodiscard]] std::optional<Ngs::FolderSnapshot> LoadStoredSnapshot(
	not_null<Main::Session*> session);
bool SaveSnapshot(
	not_null<Main::Session*> session,
	const Ngs::FolderSnapshot &snapshot);
// Stores a raw JSON snapshot string (from a settings package) or clears it.
bool SetRawSnapshot(
	not_null<Main::Session*> session,
	const QByteArray &raw);
void ClearSnapshot(not_null<Main::Session*> session);

[[nodiscard]] FilterId NewLocalFolderId(
	not_null<Main::Session*> session,
	const QSet<qint32> &extraUsed = {});

[[nodiscard]] Data::ChatFilter ToDataFilter(
	not_null<Main::Session*> session,
	const Ngs::DialogFilter &filter);
[[nodiscard]] Ngs::DialogFilter ToNgsFilter(
	not_null<Main::Session*> session,
	const Data::ChatFilter &filter);

// Persist a local (id >= 1000000) filter into the account's snapshot.
bool PersistLocalFilter(
	not_null<Main::Session*> session,
	const Data::ChatFilter &filter);
bool RemoveLocalFilter(
	not_null<Main::Session*> session,
	FilterId id);
// Copies all current Telegram folders into local copies, returns count.
int CopyTelegramFolders(not_null<Main::Session*> session);

// How many non-local entries (default + Telegram folders) are allowed before
// Telegram's folder limit locks the rest. Nagram folders never count.
[[nodiscard]] int TelegramFolderAllowance(not_null<Main::Session*> session);
[[nodiscard]] std::vector<bool> LockedFolders(
	const std::vector<Data::ChatFilter> &list,
	int allowance);

} // namespace Nagram::Chats
