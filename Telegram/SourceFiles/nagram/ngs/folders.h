#pragma once

#include "nagram/ngs/json.h"

#include <QtCore/QByteArray>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QVector>

#include <functional>
#include <optional>

namespace Nagram::Ngs {

// Nagram folders (NagramFolders.java): local dialog filters stored in prefs.
inline constexpr qint32 kLocalFolderIdBase = 1'000'000;
inline constexpr qint32 kLocalFolderIdRange = 1'000'000'000;
inline constexpr qint32 kLocalFolderIdMax =
	kLocalFolderIdBase + kLocalFolderIdRange - 1;

[[nodiscard]] bool IsLocalFolderId(qint32 filterId);
[[nodiscard]] QString FoldersStorageKey(qint64 userId); // account_<userId>

// FRAGMENT_BEGIN public-types
struct InputPeer {
	enum class Kind {
		Empty,
		Self,
		User,
		Channel,
		Chat,
		Raw, // Android-supported contextual peer (fromMessage), kept raw
	};

	Kind kind = Kind::Empty;
	qint64 id = 0; // user_id / channel_id / chat_id as stored in TL
	qint64 accessHash = 0;
	QByteArray raw; // complete TL bytes for Kind::Raw

	static InputPeer MakeEmpty();
	static InputPeer MakeSelf();
	static InputPeer MakeUser(qint64 userId, qint64 accessHash);
	static InputPeer MakeChannel(qint64 channelId, qint64 accessHash);
	static InputPeer MakeChat(qint64 chatId);
	static InputPeer MakeRaw(QByteArray tl);

	// FilterCreateActivity.saveFilterToServer conversion: positive dialog id
	// is a user; a negative one is a channel (-id) when isChannel, otherwise
	// a basic group chat (-id).
	static InputPeer FromDialogId(
		qint64 dialogId,
		qint64 accessHash,
		bool isChannel);

	friend bool operator==(const InputPeer &, const InputPeer &) = default;
};

enum class DialogFilterKind {
	Dialog, // TL_dialogFilter 0xaa472651
	Chatlist, // TL_dialogFilterChatlist 0x96537bd7
	Default, // TL_dialogFilterDefault 0x363293ae (All chats, id 0)
};

// Minimal TLRPC.DialogFilter model matching the TL layer referenced by the
// Android sources. Title entities are kept as raw TL MessageEntity objects so
// arbitrary formatting round-trips byte-for-byte.
struct DialogFilter {
	DialogFilterKind kind = DialogFilterKind::Dialog;
	qint32 id = 0;

	bool contacts = false;
	bool nonContacts = false;
	bool groups = false;
	bool broadcasts = false;
	bool bots = false;
	bool excludeMuted = false;
	bool excludeRead = false;
	bool excludeArchived = false;
	bool titleNoAnimate = false;
	bool hasMyInvites = false; // chatlist flag bit 26

	// Unknown flag bits preserved from a blob so a decode/encode cycle keeps
	// flags we do not model (known bits are always recomputed from fields).
	quint32 extraFlags = 0;

	QString title;
	QVector<QByteArray> titleEntitiesRaw; // serialized TL MessageEntity objects
	std::optional<QString> emoticon; // present -> flag bit 25
	std::optional<qint32> color; // present -> flag bit 27

	QVector<InputPeer> pinnedPeers;
	QVector<InputPeer> includePeers;
	QVector<InputPeer> excludePeers;

	[[nodiscard]] bool IsDefault() const {
		return kind == DialogFilterKind::Default;
	}

	friend bool operator==(const DialogFilter &, const DialogFilter &) = default;
};
// FRAGMENT_END public-types

[[nodiscard]] QByteArray SerializeInputPeer(const InputPeer &peer);
[[nodiscard]] QByteArray SerializeDialogFilter(const DialogFilter &filter);

// Parses one TL dialogFilter object from the start of blob; trailing bytes are
// ignored like Android's TLRPC.DialogFilter.TLdeserialize. Supports current
// TL_dialogFilter, TL_dialogFilterChatlist, TL_dialogFilterDefault and the
// legacy layer195/layer175 variants Android can still decode.
[[nodiscard]] std::optional<DialogFilter> ParseDialogFilter(const QByteArray &tl);

// Base64.NO_WRAP of the TL blob, as stored in the filters array.
[[nodiscard]] QString EncodeFolderFilterBlob(const DialogFilter &filter);
[[nodiscard]] std::optional<DialogFilter> DecodeFolderFilterBlob(
	QStringView base64);

// LOCAL_ID_BASE + random % LOCAL_ID_RANGE, retried while used.
[[nodiscard]] qint32 AllocateLocalFolderId(
	const QSet<qint32> &used,
	const std::function<quint32()> &nextRandom = {});

// Per-account JSON stored under prefs key account_<userId>:
//   {"filters":["<base64 TL_dialogFilter>",...],
//    "order":[0,1000001,...],
//    "copied":{"<telegram folder id>":<local id>}, ...unknown keys...}
// Untouched snapshots keep their original bytes and unknown members.
// Parse validates the complete schema and every record before a caller may
// replace a stored snapshot; a corrupt or partial snapshot is rejected.
class FolderSnapshot {
public:
	// Returns nullopt when rawJson is not a valid folder snapshot.
	static std::optional<FolderSnapshot> Parse(
		const QByteArray &rawJson,
		QString *error = nullptr);
	static FolderSnapshot Empty();

	[[nodiscard]] bool IsDirty() const { return dirty_; }
	// Original bytes while unmodified, otherwise compact JSON preserving
	// unknown members and untouched filter blobs.
	[[nodiscard]] QByteArray ToJson() const;
	[[nodiscard]] QString ToJsonString() const;

	// storedFilters(): valid local filters from "filters", first duplicate id
	// wins, non-local/invalid entries skipped.
	[[nodiscard]] QVector<DialogFilter> StoredFilters() const;
	// storedOrder(): every element through JSONObject.optInt(i) (fallback 0).
	[[nodiscard]] QVector<qint32> Order() const;
	// "copied" entries in object order, values through optInt(key).
	[[nodiscard]] QVector<QPair<QString, qint32>> Copied() const;
	[[nodiscard]] qint32 CopiedId(
		const QString &telegramFolderId,
		qint32 fallback = 0) const;

	// saveFilter(): rejects non-local ids. Adds or replaces the filter (local
	// id) and rewrites "filters" from the valid stored list. Untouched filter
	// strings keep their original base64 text.
	bool SetFilter(const DialogFilter &filter);
	// saveFilter(id, null): removes the filter and "copied" entries whose
	// value equals id.
	bool RemoveFilter(qint32 id);

	// saveOrder(): full order including 0 and Telegram folder ids.
	void SetOrder(const QVector<qint32> &order);

	// copyTelegramFolders(): copies non-default, non-local remote filters in
	// place (reusing the copied-map local id) or appends new copies. Returns
	// the number of copied folders. allocate receives the used local ids and
	// must return a fresh local id; by default AllocateLocalFolderId().
	int CopyFromRemote(
		const QVector<DialogFilter> &remote,
		const std::function<qint32(const QSet<qint32> &used)> &allocate = {});

private:
	Json doc_;
	QByteArray original_;
	bool dirty_ = false;
};

// Preserves unresolved/raw TL peer records from stored in updated (same id)
// so edits made through the typed desktop model never silently drop them.
void PreserveRawPeers(const DialogFilter &stored, DialogFilter &updated);

// merge(account, remote): Telegram filters keep their incoming relative order;
// stored local filters not present by id are placed in the slots the stored
// order gives them (locals missing from order are appended after remote ones).
[[nodiscard]] QVector<DialogFilter> MergeFolders(
	const FolderSnapshot &stored,
	const QVector<DialogFilter> &remote,
	bool localOnly = false);

// visible(): when onlyLocal, keep only the default filter and local ids.
[[nodiscard]] QVector<DialogFilter> VisibleFolders(
	const QVector<DialogFilter> &filters,
	bool onlyLocal);

// Maps a reordered visible folder list back onto the full folder list while
// keeping hidden entries in their original slots. Returns nullopt if order is
// not a permutation of the visible ids or the visible ids do not all occur in
// the full list.
[[nodiscard]] std::optional<QVector<qint32>> ReorderDisplayFolders(
	const QVector<qint32> &fullIds,
	const QVector<qint32> &visibleIds,
	const QVector<qint32> &newVisibleOrder);

// Removes local folder ids before sending an order to Telegram.
[[nodiscard]] QVector<qint32> TelegramFolderOrder(
	const QVector<qint32> &fullOrder);

// Telegram folder count (non-local filters), for limit checks.
[[nodiscard]] int TelegramFolderCount(const QVector<DialogFilter> &filters);

} // namespace Nagram::Ngs
