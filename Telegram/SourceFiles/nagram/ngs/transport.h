#pragma once

#include "nagram/ngs/json.h"

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QVector>

#include <optional>

namespace Nagram::Ngs {

// ---------------------------------------------------------------------------
// Chat transport: Saved Messages / private channel (ChatSyncTransport.java)
// ---------------------------------------------------------------------------

inline constexpr qint64 kChatMaxPackageSize = 4 * 1024 * 1024;
inline constexpr qint64 kChatUploadPartSize = 512 * 1024;
inline constexpr qint64 kChatDownloadChunkSize = 1024 * 1024;
inline constexpr int kChatKeepVersions = 10;

[[nodiscard]] QString ChatSyncTag();
[[nodiscard]] QString ChatFileName();
[[nodiscard]] QString ChatMimeType();

// "#nagram_sync\nv=1 d=<device> t=<time> h=<shortHash>"
[[nodiscard]] QString ChatCaption(
	const QString &device,
	qint64 time,
	const QString &hash);

// Minimal message fields the download filter looks at; the app fills these
// from its TL message/document before calling ParseChatMessage().
struct ChatMessage {
	qint64 id = 0;
	bool forwarded = false;
	QString text;
	bool hasDocument = false;
	qint64 documentSize = 0;
	QString fileName; // first TL_documentAttributeFilename, empty if none
	qint64 documentId = 0;
	qint64 accessHash = 0;
	qint32 dcId = 0;
	QByteArray fileReference;
};

struct ChatVersion {
	qint64 id = 0; // message id
	qint64 time = 0; // t from the caption
	QString device;
	QString hash;
	qint64 documentId = 0;
	qint64 accessHash = 0;
	qint32 dcId = 0;
	QByteArray fileReference;
};

// Matches the caption regex:
// "#nagram_sync\nv=1 d=([0-9a-f]{1,32}) t=(\d{1,15}) h=([0-9a-f]{1,64})"
// over the whole string.
[[nodiscard]] std::optional<ChatVersion> ParseChatCaption(const QString &caption);

// Applies ChatSyncTransport.parse() rules: not forwarded, starts with the
// tag, a document of 1..4 MiB named nagram-settings.ngs, caption matches.
[[nodiscard]] std::optional<ChatVersion> ParseChatMessage(
	const ChatMessage &message);

// Merges the messages.search and messages.getHistory results by message id
// (later wins, as HashMap.put) and returns parseable packages, newest first.
[[nodiscard]] QVector<ChatVersion> CollectChatVersions(
	const QVector<ChatMessage> &searchResults,
	const QVector<ChatMessage> &historyResults);

struct ChatUploadPlan {
	int parts = 0;
	QString fileName;
	QString mimeType;
	QString caption;
	bool forceFile = true;
	bool silent = true;
};

// Returns nullopt when the package is empty or larger than 4 MiB (receivers
// reject larger documents). The app still chooses fileId/randomId itself.
[[nodiscard]] std::optional<ChatUploadPlan> MakeChatUploadPlan(
	qint64 dataSize,
	const QString &device,
	qint64 time,
	const QString &shortHash);

// Number of upload.saveFilePart calls Android computes for a data size.
[[nodiscard]] int ChatUploadParts(qint64 dataSize);

struct ChatDownloadStep {
	bool finished = false;
	bool failed = false;
	qint64 nextOffset = 0;
};

// State transition after one upload.getFile response: abort if the total
// exceeds 4 MiB, continue at the next 1 MiB offset while full chunks arrive,
// otherwise finish.
[[nodiscard]] ChatDownloadStep ChatAfterDownloadChunk(
	qint64 totalAfterChunk,
	qint64 returnedLength);

// Message ids from index 10 onwards (sorted newest first), as Android casts
// them to int for deleteMessages.
[[nodiscard]] QVector<qint32> ChatPruneMessageIds(
	const QVector<ChatVersion> &versionsNewestFirst);

// ---------------------------------------------------------------------------
// Bot storage transport: @NextAloneBot (BotSyncTransport.java,
// CloudStorageHelper.java)
// ---------------------------------------------------------------------------

inline constexpr qint64 kBotUserId = 1433866570;
inline constexpr qsizetype kBotChunkLength = 4000;
inline constexpr int kBotMaxChunks = 400;

[[nodiscard]] QString BotUsername();
[[nodiscard]] QString BotCustomMethodSaveValue(); // saveStorageValue
[[nodiscard]] QString BotCustomMethodGetValues(); // getStorageValues
[[nodiscard]] QString BotCustomMethodDeleteValues(); // deleteStorageValues
[[nodiscard]] QString BotCustomMethodGetKeys(); // getStorageKeys
[[nodiscard]] QString BotHeadKey(); // ngs_head
[[nodiscard]] QString BotMetaKey(QStringView slot); // ngs_m_<slot>
[[nodiscard]] QString BotChunkKey(QStringView slot, int index); // ngs_c_<slot>_<index>

// Long.toString(timeMs, 36) + device.left(min(4, device.size()))
[[nodiscard]] QString BotSlot(qint64 timeMs, const QString &device);

struct BotHead {
	std::optional<QString> latest;
	std::optional<QString> previous;
};

// Classification of a stored ngs_head value at the transport/storage
// boundary: a present empty string is corrupt, not a verified absent head.
enum class StoredBotHead {
	Missing,
	Empty,
	Invalid,
	Valid,
};
[[nodiscard]] StoredBotHead ClassifyStoredBotHead(
	bool present,
	bool isString,
	const QString &value);

// Head.parse(): missing/empty/invalid JSON gives two null fields.
[[nodiscard]] BotHead ParseBotHead(const std::optional<QString> &value);
// Head.serialize(newLatest): {"l":"<newLatest>","p":"<old latest>"} where p
// is omitted when the old latest was null.
[[nodiscard]] QString SerializeBotHeadSwitch(
	const BotHead &oldHead,
	const QString &newLatest);
// Latest first, then previous when present and different.
[[nodiscard]] QStringList BotHeadSlots(const BotHead &head);
[[nodiscard]] QStringList BotMetaKeysForSlots(const QStringList &slots);

struct BotMeta {
	int count = 0;
	qint64 time = 0;
	QString device;
	QString hash;
};

// {"n":count,"t":time,"d":device,"h":hash}
[[nodiscard]] QString SerializeBotMeta(const BotMeta &meta);
// getInt("n"), getInt constraints 1..400, getLong("t"), getString("d","h").
[[nodiscard]] std::optional<BotMeta> ParseBotMeta(QStringView value);

struct BotVersion {
	qint64 id = 0; // upload time in ms
	qint64 time = 0;
	QString device;
	QString hash;
	QString slot;
	int count = 0;
};

// list(): for each head slot read metaValues["ngs_m_<slot>"], skip
// missing/invalid metadata, keep head order (latest first).
[[nodiscard]] QVector<BotVersion> ParseBotVersions(
	const std::optional<QString> &headValue,
	const QHash<QString, QString> &metaValues);

// Strict list used before upload: distinguishes a verified absent head from a
// malformed head, missing metadata or invalid metadata so a corrupt baseline
// is never mistaken for "no versions".
enum class BotDiscoveryStatus {
	VerifiedAbsent,
	Valid,
	InvalidHead,
	InvalidMetadata,
};
struct BotDiscovery {
	BotDiscoveryStatus status = BotDiscoveryStatus::VerifiedAbsent;
	QVector<BotVersion> versions;
	QStringList damagedSlots;
};
[[nodiscard]] BotDiscovery DiscoverBotVersions(
	const std::optional<QString> &headValue,
	const QHash<QString, QString> &metaValues);
// Browse-only variant: keeps healthy versions from a valid head and reports
// slots whose metadata is missing or damaged instead of failing the whole list.
[[nodiscard]] BotDiscovery BrowseBotVersions(
	const std::optional<QString> &headValue,
	const QHash<QString, QString> &metaValues);

// Base64 (standard, no line breaks) split into 4000-character chunks.
// nullopt when the result would exceed 400 chunks.
[[nodiscard]] std::optional<QStringList> EncodeBotChunks(const QByteArray &data);
// Concatenates the values and Base64-decodes them.
[[nodiscard]] std::optional<QByteArray> DecodeBotChunks(const QStringList &chunks);
// Chunk keys ngs_c_<slot>_0..count-1 for download().
[[nodiscard]] QStringList BotChunkKeys(QStringView slot, int count);

struct BotUploadPlan {
	QString slot;
	QStringList chunks;
	QStringList chunkKeys;
	QString metaKey;
	QString metaValue;
	QString headKey;
};

// Everything up to, but not including, reading and switching ngs_head.
// Returns nullopt when Base64 chunks exceed 400.
[[nodiscard]] std::optional<BotUploadPlan> MakeBotUploadPlan(
	const QByteArray &data,
	const QString &device,
	qint64 timeMs,
	const QString &shortHash);

struct BotHeadSwitch {
	QString newHeadValue;
	std::optional<QString> obsoleteSlot;
};

// Reads the current head right before switching: produces the new head JSON
// and the old previous slot that should be deleted after the switch (when it
// is neither the new slot nor the old latest).
[[nodiscard]] BotHeadSwitch SwitchBotHead(
	const std::optional<QString> &headValue,
	const QString &newSlot);

// deleteSlot(): meta key plus chunk keys 0..n-1 where n comes from stored meta
// ("n" clamped to 0..400) when parseable, otherwise knownCount.
[[nodiscard]] QStringList BotDeleteSlotKeys(
	QStringView slot,
	int knownCount,
	const std::optional<QString> &storedMetaValue);

} // namespace Nagram::Ngs
