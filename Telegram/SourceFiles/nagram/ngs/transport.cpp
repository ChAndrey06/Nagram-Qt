#include "nagram/ngs/transport.h"

#include <QtCore/QRegularExpression>

#include <algorithm>
#include <limits>

namespace Nagram::Ngs {
namespace {

QString Base36(qint64 value) {
	if (value == 0) {
		return QStringLiteral("0");
	}
	auto negative = value < 0;
	auto magnitude = quint64(negative ? -(value + 1) : value);
	if (negative) {
		++magnitude;
	}
	static constexpr auto digits = "0123456789abcdefghijklmnopqrstuvwxyz";
	QString out;
	while (magnitude != 0) {
		out.prepend(QChar(digits[magnitude % 36]));
		magnitude /= 36;
	}
	if (negative) {
		out.prepend(u'-');
	}
	return out;
}

} // namespace

QString ChatSyncTag() {
	return QStringLiteral("#nagram_sync");
}

QString ChatFileName() {
	return QStringLiteral("nagram-settings.ngs");
}

QString ChatMimeType() {
	return QStringLiteral("application/octet-stream");
}

QString ChatCaption(const QString &device, qint64 time, const QString &hash) {
	return ChatSyncTag()
		+ QStringLiteral("\nv=1 d=")
		+ device
		+ QStringLiteral(" t=")
		+ QString::number(time)
		+ QStringLiteral(" h=")
		+ hash;
}

std::optional<ChatVersion> ParseChatCaption(const QString &caption) {
	static const auto pattern = QRegularExpression(
		QStringLiteral("\\A#nagram_sync\\nv=1 d=([0-9a-f]{1,32}) "
			"t=([0-9]{1,15}) h=([0-9a-f]{1,64})\\z"));
	const auto match = pattern.match(caption);
	if (!match.hasMatch()) {
		return std::nullopt;
	}
	auto ok = false;
	const auto time = match.captured(2).toLongLong(&ok);
	if (!ok) {
		return std::nullopt;
	}
	return ChatVersion{
		.id = 0,
		.time = time,
		.device = match.captured(1),
		.hash = match.captured(3),
		.documentId = 0,
		.accessHash = 0,
		.dcId = 0,
		.fileReference = {},
	};
}

std::optional<ChatVersion> ParseChatMessage(const ChatMessage &message) {
	if (message.forwarded
		|| !message.text.startsWith(ChatSyncTag())
		|| !message.hasDocument
		|| message.documentSize <= 0
		|| message.documentSize > kChatMaxPackageSize
		|| message.fileName != ChatFileName()) {
		return std::nullopt;
	}
	auto version = ParseChatCaption(message.text);
	if (!version) {
		return std::nullopt;
	}
	version->id = message.id;
	version->documentId = message.documentId;
	version->accessHash = message.accessHash;
	version->dcId = message.dcId;
	version->fileReference = message.fileReference;
	return version;
}

QVector<ChatVersion> CollectChatVersions(
		const QVector<ChatMessage> &searchResults,
		const QVector<ChatMessage> &historyResults) {
	auto merged = QHash<qint64, ChatMessage>();
	for (const auto &message : searchResults) {
		merged.insert(message.id, message);
	}
	for (const auto &message : historyResults) {
		merged.insert(message.id, message);
	}
	auto versions = QVector<ChatVersion>();
	for (const auto &message : merged) {
		if (auto version = ParseChatMessage(message)) {
			versions.push_back(std::move(*version));
		}
	}
	std::sort(versions.begin(), versions.end(), [](const ChatVersion &a, const ChatVersion &b) {
		return a.id > b.id;
	});
	return versions;
}

int ChatUploadParts(qint64 dataSize) {
	if (dataSize <= 0) {
		return 1;
	}
	const auto parts = (dataSize / kChatUploadPartSize)
		+ ((dataSize % kChatUploadPartSize) != 0 ? 1 : 0);
	return int(std::max<qint64>(1, parts));
}

std::optional<ChatUploadPlan> MakeChatUploadPlan(
		qint64 dataSize,
		const QString &device,
		qint64 time,
		const QString &shortHash) {
	if (dataSize <= 0 || dataSize > kChatMaxPackageSize) {
		return std::nullopt;
	}
	return ChatUploadPlan{
		.parts = ChatUploadParts(dataSize),
		.fileName = ChatFileName(),
		.mimeType = ChatMimeType(),
		.caption = ChatCaption(device, time, shortHash),
		.forceFile = true,
		.silent = true,
	};
}

ChatDownloadStep ChatAfterDownloadChunk(
		qint64 totalAfterChunk,
		qint64 returnedLength) {
	if (totalAfterChunk > kChatMaxPackageSize) {
		return ChatDownloadStep{
			.finished = true,
			.failed = true,
			.nextOffset = 0,
		};
	}
	if (returnedLength == kChatDownloadChunkSize) {
		return ChatDownloadStep{
			.finished = false,
			.failed = false,
			.nextOffset = totalAfterChunk,
		};
	}
	return ChatDownloadStep{
		.finished = true,
		.failed = false,
		.nextOffset = totalAfterChunk,
	};
}

QVector<qint32> ChatPruneMessageIds(
		const QVector<ChatVersion> &versionsNewestFirst) {
	auto ids = QVector<qint32>();
	if (versionsNewestFirst.size() <= kChatKeepVersions) {
		return ids;
	}
	for (auto i = kChatKeepVersions; i < versionsNewestFirst.size(); ++i) {
		ids.push_back(qint32(versionsNewestFirst[i].id));
	}
	return ids;
}

QString BotUsername() {
	return QStringLiteral("NextAloneBot");
}

QString BotCustomMethodSaveValue() {
	return QStringLiteral("saveStorageValue");
}

QString BotCustomMethodGetValues() {
	return QStringLiteral("getStorageValues");
}

QString BotCustomMethodDeleteValues() {
	return QStringLiteral("deleteStorageValues");
}

QString BotCustomMethodGetKeys() {
	return QStringLiteral("getStorageKeys");
}

QString BotHeadKey() {
	return QStringLiteral("ngs_head");
}

QString BotMetaKey(QStringView slot) {
	return QStringLiteral("ngs_m_") + slot.toString();
}

QString BotChunkKey(QStringView slot, int index) {
	return QStringLiteral("ngs_c_")
		+ slot.toString()
		+ QLatin1Char('_')
		+ QString::number(index);
}

QString BotSlot(qint64 timeMs, const QString &device) {
	return Base36(timeMs) + device.left(std::min<qsizetype>(4, device.size()));
}

StoredBotHead ClassifyStoredBotHead(
		bool present,
		bool isString,
		const QString &value) {
	if (!present) {
		return StoredBotHead::Missing;
	} else if (!isString) {
		return StoredBotHead::Invalid;
	} else if (value.isEmpty()) {
		return StoredBotHead::Empty;
	}
	return StoredBotHead::Valid;
}

BotHead ParseBotHead(const std::optional<QString> &value) {
	auto head = BotHead();
	if (!value || value->isEmpty()) {
		return head;
	}
	auto parsed = Json::Parse(value->toUtf8());
	if (!parsed || !parsed->IsObject()) {
		return head;
	}
	if (const auto *latest = parsed->Find(QStringLiteral("l"))) {
		head.latest = Json::JavaStringValue(*latest);
	}
	if (const auto *previous = parsed->Find(QStringLiteral("p"))) {
		head.previous = Json::JavaStringValue(*previous);
	}
	return head;
}

QString SerializeBotHeadSwitch(
		const BotHead &oldHead,
		const QString &newLatest) {
	auto object = Json::MakeObject();
	object.Insert(QStringLiteral("l"), Json::MakeString(newLatest));
	if (oldHead.latest) {
		object.Insert(QStringLiteral("p"), Json::MakeString(*oldHead.latest));
	}
	return object.ToJsonString();
}

QStringList BotHeadSlots(const BotHead &head) {
	auto slotList = QStringList();
	if (head.latest) {
		slotList.push_back(*head.latest);
	}
	if (head.previous && (!head.latest || *head.previous != *head.latest)) {
		slotList.push_back(*head.previous);
	}
	return slotList;
}

QStringList BotMetaKeysForSlots(const QStringList &slotsForMeta) {
	auto keys = QStringList();
	keys.reserve(slotsForMeta.size());
	for (const auto &slot : slotsForMeta) {
		keys.push_back(BotMetaKey(slot));
	}
	return keys;
}

QString SerializeBotMeta(const BotMeta &meta) {
	auto object = Json::MakeObject();
	object.Insert(QStringLiteral("n"), Json::MakeInt(meta.count));
	object.Insert(QStringLiteral("t"), Json::MakeLong(meta.time));
	object.Insert(QStringLiteral("d"), Json::MakeString(meta.device));
	object.Insert(QStringLiteral("h"), Json::MakeString(meta.hash));
	return object.ToJsonString();
}

std::optional<BotMeta> ParseBotMeta(QStringView value) {
	auto parsed = Json::Parse(value.toUtf8());
	if (!parsed || !parsed->IsObject()) {
		return std::nullopt;
	}
	const auto *countValue = parsed->Find(QStringLiteral("n"));
	const auto *timeValue = parsed->Find(QStringLiteral("t"));
	const auto *deviceValue = parsed->Find(QStringLiteral("d"));
	const auto *hashValue = parsed->Find(QStringLiteral("h"));
	if (!countValue || !timeValue || !deviceValue || !hashValue) {
		return std::nullopt;
	}
	const auto count = countValue->TryInt32();
	const auto time = timeValue->TryInt64();
	if (!count || *count <= 0 || *count > kBotMaxChunks || !time) {
		return std::nullopt;
	}
	return BotMeta{
		.count = *count,
		.time = *time,
		.device = Json::JavaStringValue(*deviceValue),
		.hash = Json::JavaStringValue(*hashValue),
	};
}

QVector<BotVersion> ParseBotVersions(
		const std::optional<QString> &headValue,
		const QHash<QString, QString> &metaValues) {
	const auto head = ParseBotHead(headValue);
	const auto slotList = BotHeadSlots(head);
	auto versions = QVector<BotVersion>();
	for (const auto &slot : slotList) {
		const auto key = BotMetaKey(slot);
		const auto found = metaValues.constFind(key);
		if (found == metaValues.constEnd() || found->isEmpty()) {
			continue;
		}
		auto meta = ParseBotMeta(*found);
		if (!meta) {
			continue;
		}
		versions.push_back(BotVersion{
			.id = meta->time,
			.time = meta->time,
			.device = meta->device,
			.hash = meta->hash,
			.slot = slot,
			.count = meta->count,
		});
	}
	return versions;
}

BotDiscovery DiscoverBotVersionsImpl(
		const std::optional<QString> &headValue,
		const QHash<QString, QString> &metaValues,
		bool strict) {
	if (!headValue || headValue->isEmpty()) {
		return { BotDiscoveryStatus::VerifiedAbsent, {}, {} };
	}
	const auto parsed = Json::Parse(headValue->toUtf8());
	if (!parsed || !parsed->IsObject()) {
		return { BotDiscoveryStatus::InvalidHead, {}, {} };
	}
	const auto hasLatest = parsed->Find(QStringLiteral("l")) != nullptr;
	const auto hasPrevious = parsed->Find(QStringLiteral("p")) != nullptr;
	if (!hasLatest && !hasPrevious) {
		return { BotDiscoveryStatus::InvalidHead, {}, {} };
	}
	const auto head = ParseBotHead(headValue);
	const auto slotList = BotHeadSlots(head);
	if (slotList.isEmpty()
		|| std::any_of(slotList.begin(), slotList.end(), [](const QString &slot) {
			return slot.isEmpty();
		})) {
		return { BotDiscoveryStatus::InvalidHead, {}, {} };
	}
	auto versions = QVector<BotVersion>();
	auto damaged = QStringList();
	for (const auto &slot : slotList) {
		const auto key = BotMetaKey(slot);
		const auto found = metaValues.constFind(key);
		if (found == metaValues.constEnd() || found->isEmpty()) {
			if (strict) {
				return { BotDiscoveryStatus::InvalidMetadata, {}, {} };
			}
			damaged.push_back(slot);
			continue;
		}
		const auto meta = ParseBotMeta(*found);
		if (!meta) {
			if (strict) {
				return { BotDiscoveryStatus::InvalidMetadata, {}, {} };
			}
			damaged.push_back(slot);
			continue;
		}
		versions.push_back(BotVersion{
			.id = meta->time,
			.time = meta->time,
			.device = meta->device,
			.hash = meta->hash,
			.slot = slot,
			.count = meta->count,
		});
	}
	return {
		BotDiscoveryStatus::Valid,
		std::move(versions),
		std::move(damaged),
	};
}

BotDiscovery DiscoverBotVersions(
		const std::optional<QString> &headValue,
		const QHash<QString, QString> &metaValues) {
	return DiscoverBotVersionsImpl(headValue, metaValues, true);
}

BotDiscovery BrowseBotVersions(
		const std::optional<QString> &headValue,
		const QHash<QString, QString> &metaValues) {
	return DiscoverBotVersionsImpl(headValue, metaValues, false);
}

std::optional<QStringList> EncodeBotChunks(const QByteArray &data) {
	const auto encoded = QString::fromLatin1(data.toBase64());
	auto chunks = QStringList();
	for (auto i = qsizetype(0); i < encoded.size(); i += kBotChunkLength) {
		chunks.push_back(encoded.mid(i, kBotChunkLength));
	}
	if (chunks.size() > kBotMaxChunks) {
		return std::nullopt;
	}
	return chunks;
}

std::optional<QByteArray> DecodeBotChunks(const QStringList &chunks) {
	auto joined = QByteArray();
	for (const auto &chunk : chunks) {
		joined.append(chunk.toLatin1());
	}
	const auto decoded = QByteArray::fromBase64Encoding(
		joined,
		QByteArray::AbortOnBase64DecodingErrors);
	if (!decoded) {
		return std::nullopt;
	}
	return decoded.decoded;
}

QStringList BotChunkKeys(QStringView slot, int count) {
	auto keys = QStringList();
	keys.reserve(count);
	for (auto i = 0; i < count; ++i) {
		keys.push_back(BotChunkKey(slot, i));
	}
	return keys;
}

std::optional<BotUploadPlan> MakeBotUploadPlan(
		const QByteArray &data,
		const QString &device,
		qint64 timeMs,
		const QString &shortHash) {
	auto chunks = EncodeBotChunks(data);
	if (!chunks) {
		return std::nullopt;
	}
	const auto slot = BotSlot(timeMs, device);
	const auto chunkCount = int(chunks->size());
	const auto meta = BotMeta{
		.count = chunkCount,
		.time = timeMs,
		.device = device,
		.hash = shortHash,
	};
	return BotUploadPlan{
		.slot = slot,
		.chunks = std::move(*chunks),
		.chunkKeys = BotChunkKeys(slot, chunkCount),
		.metaKey = BotMetaKey(slot),
		.metaValue = SerializeBotMeta(meta),
		.headKey = BotHeadKey(),
	};
}

BotHeadSwitch SwitchBotHead(
		const std::optional<QString> &headValue,
		const QString &newSlot) {
	const auto oldHead = ParseBotHead(headValue);
	auto result = BotHeadSwitch();
	result.newHeadValue = SerializeBotHeadSwitch(oldHead, newSlot);
	if (oldHead.previous
		&& *oldHead.previous != newSlot
		&& (!oldHead.latest || *oldHead.previous != *oldHead.latest)) {
		result.obsoleteSlot = oldHead.previous;
	}
	return result;
}

QStringList BotDeleteSlotKeys(
		QStringView slot,
		int knownCount,
		const std::optional<QString> &storedMetaValue) {
	auto count = knownCount;
	if (storedMetaValue) {
		if (auto parsed = Json::Parse(storedMetaValue->toUtf8());
			parsed && parsed->IsObject()) {
			if (const auto *countValue = parsed->Find(QStringLiteral("n"))) {
				if (const auto n = countValue->TryInt32()) {
					count = std::min(kBotMaxChunks, *n);
				}
			}
		}
	}
	count = std::clamp(count, 0, kBotMaxChunks);
	auto keys = QStringList();
	keys.push_back(BotMetaKey(slot));
	for (auto i = 0; i < count; ++i) {
		keys.push_back(BotChunkKey(slot, i));
	}
	return keys;
}

} // namespace Nagram::Ngs
