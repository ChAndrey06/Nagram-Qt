#include "nagram/ngs/folders.h"

#include <QtCore/QRandomGenerator>

#include <algorithm>

namespace Nagram::Ngs {
namespace {

constexpr quint32 kVectorConstructor = 0x1cb5c415;
constexpr quint32 kTextWithEntitiesConstructor = 0x751f3146;

constexpr quint32 kDialogFilterConstructor = 0xaa472651;
constexpr quint32 kDialogFilterLayer195Constructor = 0x5fb5523b;
constexpr quint32 kDialogFilterLayer175Constructor = 0x7438f7e8;
constexpr quint32 kDialogFilterChatlistConstructor = 0x96537bd7;
constexpr quint32 kDialogFilterChatlistLayer195Constructor = 0x9fe28ea4;
constexpr quint32 kDialogFilterChatlistLayer175Constructor = 0xd64a04a8;
constexpr quint32 kDialogFilterDefaultConstructor = 0x363293ae;

constexpr quint32 kInputPeerEmptyConstructor = 0x7f3b18ea;
constexpr quint32 kInputPeerSelfConstructor = 0x7da07ec9;
constexpr quint32 kInputPeerUserConstructor = 0xdde8a54c;
constexpr quint32 kInputPeerUserLayer131Constructor = 0x7b8e7de6;
constexpr quint32 kInputPeerChannelConstructor = 0x27bcbbfc;
constexpr quint32 kInputPeerChannelLayer131Constructor = 0x20adaef8;
constexpr quint32 kInputPeerChatConstructor = 0x35a95cb9;
constexpr quint32 kInputPeerChatLayer131Constructor = 0x179be863;
constexpr quint32 kInputPeerUserFromMessageConstructor = 0xa87b0a1c;
constexpr quint32 kInputPeerChannelFromMessageConstructor = 0xbd2a0840;
constexpr quint32 kInputPeerUserFromMessageLayer131Constructor = 0x17bae2e6;
constexpr quint32 kInputPeerChannelFromMessageLayer131Constructor = 0x9c95f7bb;

constexpr int kMaxTlNesting = 16;

constexpr quint32 kFlag0 = 1u << 0; // contacts
constexpr quint32 kFlag1 = 1u << 1; // non_contacts
constexpr quint32 kFlag2 = 1u << 2; // groups
constexpr quint32 kFlag3 = 1u << 3; // broadcasts
constexpr quint32 kFlag4 = 1u << 4; // bots
constexpr quint32 kFlag11 = 1u << 11; // exclude_muted
constexpr quint32 kFlag12 = 1u << 12; // exclude_read
constexpr quint32 kFlag13 = 1u << 13; // exclude_archived
constexpr quint32 kFlag25 = 1u << 25; // emoticon
constexpr quint32 kFlag26 = 1u << 26; // chatlist has_my_invites
constexpr quint32 kFlag27 = 1u << 27; // color
constexpr quint32 kFlag28 = 1u << 28; // title_noanimate

constexpr quint32 kDialogBaseBits =
	kFlag0 | kFlag1 | kFlag2 | kFlag3 | kFlag4 | kFlag11 | kFlag12 | kFlag13;
constexpr quint32 kDialogKnownBits =
	kDialogBaseBits | kFlag25 | kFlag27 | kFlag28;
constexpr quint32 kDialogLayer195KnownBits =
	kDialogBaseBits | kFlag25 | kFlag27;
constexpr quint32 kDialogLayer175KnownBits =
	kDialogBaseBits | kFlag25;
constexpr quint32 kChatlistKnownBits =
	kFlag25 | kFlag26 | kFlag27 | kFlag28;

class Writer {
public:
	void UInt32(quint32 value) {
		for (auto i = 0; i != 4; ++i) {
			data_.append(char((value >> (i * 8)) & 0xFF));
		}
	}
	void Int32(qint32 value) {
		UInt32(quint32(value));
	}
	void Int64(qint64 value) {
		const auto bits = quint64(value);
		for (auto i = 0; i != 8; ++i) {
			data_.append(char((bits >> (i * 8)) & 0xFF));
		}
	}
	void Raw(const QByteArray &bytes) {
		data_.append(bytes);
	}
	void TlString(const QString &value) {
		const auto bytes = value.toUtf8();
		const auto size = bytes.size();
		qsizetype prefix = 0;
		if (size <= 253) {
			data_.append(char(size));
			prefix = 1;
		} else {
			data_.append(char(254));
			data_.append(char(size & 0xFF));
			data_.append(char((size >> 8) & 0xFF));
			data_.append(char((size >> 16) & 0xFF));
			prefix = 4;
		}
		data_.append(bytes);
		auto padding = (4 - ((size + prefix) % 4)) % 4;
		while (padding-- > 0) {
			data_.append(char(0));
		}
	}
	[[nodiscard]] const QByteArray &Data() const {
		return data_;
	}

private:
	QByteArray data_;
};

class Reader {
public:
	explicit Reader(const QByteArray &data) : data_(data) {
	}

	[[nodiscard]] qsizetype Position() const {
		return pos_;
	}
	[[nodiscard]] qsizetype Remaining() const {
		return data_.size() - pos_;
	}

	bool Int32(qint32 &value) {
		quint32 bits = 0;
		if (!UInt32(bits)) {
			return false;
		}
		value = qint32(bits);
		return true;
	}
	bool UInt32(quint32 &value) {
		if (Remaining() < 4) {
			return false;
		}
		quint32 bits = 0;
		for (auto i = 0; i != 4; ++i) {
			bits |= quint32(quint8(data_[pos_ + i])) << (i * 8);
		}
		pos_ += 4;
		value = bits;
		return true;
	}
	bool Int64(qint64 &value) {
		if (Remaining() < 8) {
			return false;
		}
		quint64 bits = 0;
		for (auto i = 0; i != 8; ++i) {
			bits |= quint64(quint8(data_[pos_ + i])) << (i * 8);
		}
		pos_ += 8;
		value = qint64(bits);
		return true;
	}
	bool Skip(qsizetype bytes) {
		if (bytes < 0 || Remaining() < bytes) {
			return false;
		}
		pos_ += bytes;
		return true;
	}
	bool Raw(qsizetype bytes, QByteArray *out = nullptr) {
		if (bytes < 0 || Remaining() < bytes) {
			return false;
		}
		if (out) {
			*out = data_.mid(pos_, bytes);
		}
		pos_ += bytes;
		return true;
	}
	bool TlString(QString &value) {
		if (Remaining() < 1) {
			return false;
		}
		const auto first = quint8(data_[pos_++]);
		qsizetype size = 0;
		qsizetype prefix = 0;
		if (first < 254) {
			size = first;
			prefix = 1;
		} else {
			if (Remaining() < 3) {
				return false;
			}
			size = qsizetype(quint8(data_[pos_]))
				| (qsizetype(quint8(data_[pos_ + 1])) << 8)
				| (qsizetype(quint8(data_[pos_ + 2])) << 16);
			pos_ += 3;
			prefix = 4;
		}
		if (size < 0 || Remaining() < size) {
			return false;
		}
		const auto bytes = data_.mid(pos_, size);
		pos_ += size;
		const auto padding = (4 - ((size + prefix) % 4)) % 4;
		if (!Skip(padding)) {
			return false;
		}
		value = QString::fromUtf8(bytes);
		return true;
	}
	QByteArray Slice(qsizetype from) const {
		return data_.mid(from, pos_ - from);
	}

private:
	const QByteArray &data_;
	qsizetype pos_ = 0;
};

bool ParseInputPeer(Reader &reader, InputPeer &peer, int depth = 0) {
	if (depth >= kMaxTlNesting) {
		return false;
	}
	const auto start = reader.Position();
	qint32 constructor = 0;
	if (!reader.Int32(constructor)) {
		return false;
	}
	switch (quint32(constructor)) {
	case kInputPeerEmptyConstructor:
		peer = InputPeer::MakeEmpty();
		return true;
	case kInputPeerSelfConstructor:
		peer = InputPeer::MakeSelf();
		return true;
	case kInputPeerUserConstructor: {
		qint64 id = 0, hash = 0;
		if (!reader.Int64(id) || !reader.Int64(hash)) {
			return false;
		}
		peer = InputPeer::MakeUser(id, hash);
		return true;
	}
	case kInputPeerUserLayer131Constructor: {
		qint32 id = 0;
		qint64 hash = 0;
		if (!reader.Int32(id) || !reader.Int64(hash)) {
			return false;
		}
		peer = InputPeer::MakeUser(id, hash);
		return true;
	}
	case kInputPeerChannelConstructor: {
		qint64 id = 0, hash = 0;
		if (!reader.Int64(id) || !reader.Int64(hash)) {
			return false;
		}
		peer = InputPeer::MakeChannel(id, hash);
		return true;
	}
	case kInputPeerChannelLayer131Constructor: {
		qint32 id = 0;
		qint64 hash = 0;
		if (!reader.Int32(id) || !reader.Int64(hash)) {
			return false;
		}
		peer = InputPeer::MakeChannel(id, hash);
		return true;
	}
	case kInputPeerChatConstructor: {
		qint64 id = 0;
		if (!reader.Int64(id)) {
			return false;
		}
		peer = InputPeer::MakeChat(id);
		return true;
	}
	case kInputPeerChatLayer131Constructor: {
		qint32 id = 0;
		if (!reader.Int32(id)) {
			return false;
		}
		peer = InputPeer::MakeChat(id);
		return true;
	}
	case kInputPeerUserFromMessageConstructor:
	case kInputPeerChannelFromMessageConstructor: {
		InputPeer nested;
		if (!ParseInputPeer(reader, nested, depth + 1)
			|| !reader.Skip(12)) {
			return false;
		}
		peer = InputPeer::MakeRaw(reader.Slice(start));
		return true;
	}
	case kInputPeerUserFromMessageLayer131Constructor:
	case kInputPeerChannelFromMessageLayer131Constructor: {
		InputPeer nested;
		if (!ParseInputPeer(reader, nested, depth + 1)
			|| !reader.Skip(8)) {
			return false;
		}
		peer = InputPeer::MakeRaw(reader.Slice(start));
		return true;
	}
	default:
		return false;
	}
}

bool ParsePeerVector(Reader &reader, QVector<InputPeer> &peers) {
	qint32 constructor = 0;
	qint32 count = 0;
	if (!reader.Int32(constructor)
		|| quint32(constructor) != kVectorConstructor
		|| !reader.Int32(count)
		|| count < 0
		|| qsizetype(count) > reader.Remaining() / 4) {
		return false;
	}
	peers.clear();
	peers.reserve(count);
	for (auto i = 0; i < count; ++i) {
		InputPeer peer;
		if (!ParseInputPeer(reader, peer)) {
			return false;
		}
		peers.push_back(peer);
	}
	return true;
}

void WritePeerVector(Writer &writer, const QVector<InputPeer> &peers) {
	writer.UInt32(kVectorConstructor);
	writer.Int32(qint32(peers.size()));
	for (const auto &peer : peers) {
		const auto bytes = SerializeInputPeer(peer);
		writer.Raw(bytes);
	}
}

bool SkipInputPeer(Reader &reader, int depth = 0) {
	if (depth >= kMaxTlNesting) {
		return false;
	}
	qint32 constructor = 0;
	if (!reader.Int32(constructor)) {
		return false;
	}
	switch (quint32(constructor)) {
	case kInputPeerEmptyConstructor:
	case kInputPeerSelfConstructor:
		return true;
	case kInputPeerUserConstructor:
	case kInputPeerChannelConstructor:
		return reader.Skip(16);
	case kInputPeerUserLayer131Constructor:
		return reader.Skip(12);
	case kInputPeerChatConstructor:
		return reader.Skip(8);
	case kInputPeerChatLayer131Constructor:
		return reader.Skip(4);
	case kInputPeerUserFromMessageConstructor:
	case kInputPeerChannelFromMessageConstructor:
		return SkipInputPeer(reader, depth + 1) && reader.Skip(12);
	case kInputPeerUserFromMessageLayer131Constructor:
	case kInputPeerChannelFromMessageLayer131Constructor:
		return SkipInputPeer(reader, depth + 1) && reader.Skip(8);
	default:
		return false;
	}
}

bool SkipInputUser(Reader &reader, int depth = 0) {
	if (depth >= kMaxTlNesting) {
		return false;
	}
	qint32 constructor = 0;
	if (!reader.Int32(constructor)) {
		return false;
	}
	switch (quint32(constructor)) {
	case 0xb98886cf: // inputUserEmpty
	case 0xf7c1b13f: // inputUserSelf
		return true;
	case 0xf21158c6: // inputUser (user_id:long, access_hash:long)
		return reader.Skip(16);
	case 0xd8292816: // inputUser_layer132 (user_id:int, access_hash:long)
		return reader.Skip(12);
	case 0x1da448e2: // inputUserFromMessage (peer, msg_id:int, user_id:long)
		return SkipInputPeer(reader, depth + 1) && reader.Skip(12);
	case 0x2d117597: // inputUserFromMessage_layer132 (peer, msg_id:int, user_id:int)
		return SkipInputPeer(reader, depth + 1) && reader.Skip(8);
	default:
		return false;
	}
}

bool SkipMessageEntity(Reader &reader) {
	qint32 constructor = 0;
	if (!reader.Int32(constructor)) {
		return false;
	}
	switch (quint32(constructor)) {
	case 0x208e68c9: // inputMessageEntityMentionName (offset, length, InputUser)
		return reader.Skip(8) && SkipInputUser(reader);
	case 0x6cef8ac7: // botCommand
	case 0x64e475c2: // email
	case 0xbb92ba95: // unknown
	case 0x6ed02538: // url
	case 0x826f8b60: // italic
	case 0xfa04579d: // mention
	case 0x32ca960f: // spoiler
	case 0x4c4e743f: // cashtag
	case 0xbd610bc9: // bold
	case 0x6f635b0d: // hashtag
	case 0x28a20571: // code
	case 0xbf0693d4: // strike
	case 0x9c4e7e8b: // underline
	case 0x761e6af4: // bankCard
	case 0x9b69e34b: // phone
	case 0x20df5d0: // blockquote_layer180
	case 0x71777116: // diffInsert
	case 0x652c1c5: // diffDelete
	case 0xfdabbfcd: // tonAddress
		return reader.Skip(8); // offset, length
	case 0xf1ccaaac: // blockquote (flags, offset, length)
		return reader.Skip(12);
	case 0x73924be0: // pre
	case 0x76a6d327: // textUrl
	case 0xc6c1e5a7: { // diffReplace (offset, length, old_text:string)
		QString ignored;
		return reader.Skip(8) && reader.TlString(ignored);
	}
	case 0xdc7b1140: // mentionName (int64 user_id)
	case 0xc8cf05f8: // customEmoji (int64 document_id)
		return reader.Skip(16);
	case 0x352dca58: // mentionName_layer131 (int32 user_id)
		return reader.Skip(12);
	case 0x904ac7c7: // formattedDate (flags, offset, length, date)
		return reader.Skip(16);
	default:
		return false;
	}
}

bool ParseTitle(Reader &reader, QString &title, QVector<QByteArray> &entities) {
	qint32 constructor = 0;
	if (!reader.Int32(constructor)
		|| quint32(constructor) != kTextWithEntitiesConstructor
		|| !reader.TlString(title)) {
		return false;
	}
	qint32 vectorConstructor = 0;
	qint32 count = 0;
	if (!reader.Int32(vectorConstructor)
		|| quint32(vectorConstructor) != kVectorConstructor
		|| !reader.Int32(count)
		|| count < 0
		|| qsizetype(count) > reader.Remaining() / 4) {
		return false;
	}
	entities.clear();
	entities.reserve(count);
	for (auto i = 0; i < count; ++i) {
		const auto start = reader.Position();
		if (!SkipMessageEntity(reader)) {
			return false;
		}
		entities.push_back(reader.Slice(start));
	}
	return true;
}

void WriteTitle(Writer &writer, const DialogFilter &filter) {
	writer.UInt32(kTextWithEntitiesConstructor);
	writer.TlString(filter.title);
	writer.UInt32(kVectorConstructor);
	writer.Int32(qint32(filter.titleEntitiesRaw.size()));
	for (const auto &entity : filter.titleEntitiesRaw) {
		writer.Raw(entity);
	}
}

bool ParseDialogFilterBody(
		Reader &reader,
		DialogFilter &filter,
		quint32 flags,
		bool withEntities,
		bool withColor,
		bool withTitleNoAnimate,
		quint32 knownBits) {
	filter.contacts = (flags & kFlag0) != 0;
	filter.nonContacts = (flags & kFlag1) != 0;
	filter.groups = (flags & kFlag2) != 0;
	filter.broadcasts = (flags & kFlag3) != 0;
	filter.bots = (flags & kFlag4) != 0;
	filter.excludeMuted = (flags & kFlag11) != 0;
	filter.excludeRead = (flags & kFlag12) != 0;
	filter.excludeArchived = (flags & kFlag13) != 0;
	filter.titleNoAnimate = withTitleNoAnimate && ((flags & kFlag28) != 0);
	filter.extraFlags = flags & ~knownBits;
	qint32 id = 0;
	if (!reader.Int32(id)) {
		return false;
	}
	filter.id = id;
	if (withEntities) {
		if (!ParseTitle(reader, filter.title, filter.titleEntitiesRaw)) {
			return false;
		}
	} else {
		if (!reader.TlString(filter.title)) {
			return false;
		}
	}
	if (flags & kFlag25) {
		QString emoticon;
		if (!reader.TlString(emoticon)) {
			return false;
		}
		filter.emoticon = emoticon;
	}
	if (withColor && (flags & kFlag27)) {
		qint32 color = 0;
		if (!reader.Int32(color)) {
			return false;
		}
		filter.color = color;
	}
	return true;
}

bool ParseChatlistBody(
		Reader &reader,
		DialogFilter &filter,
		quint32 flags,
		bool withEntities,
		bool withColor,
		bool withTitleNoAnimate,
		quint32 knownBits) {
	filter.hasMyInvites = (flags & kFlag26) != 0;
	filter.titleNoAnimate = withTitleNoAnimate && ((flags & kFlag28) != 0);
	filter.extraFlags = flags & ~knownBits;
	qint32 id = 0;
	if (!reader.Int32(id)) {
		return false;
	}
	filter.id = id;
	if (withEntities) {
		if (!ParseTitle(reader, filter.title, filter.titleEntitiesRaw)) {
			return false;
		}
	} else {
		if (!reader.TlString(filter.title)) {
			return false;
		}
	}
	if (flags & kFlag25) {
		QString emoticon;
		if (!reader.TlString(emoticon)) {
			return false;
		}
		filter.emoticon = emoticon;
	}
	if (withColor && (flags & kFlag27)) {
		qint32 color = 0;
		if (!reader.Int32(color)) {
			return false;
		}
		filter.color = color;
	}
	if (!ParsePeerVector(reader, filter.pinnedPeers)
		|| !ParsePeerVector(reader, filter.includePeers)) {
		return false;
	}
	return true;
}

QByteArray EncodeBase64(const QByteArray &data) {
	return data.toBase64();
}

bool DecodeBase64(QStringView text, QByteArray &out) {
	const auto latin = text.toString().toLatin1();
	const auto decoded = QByteArray::fromBase64Encoding(
		latin,
		QByteArray::AbortOnBase64DecodingErrors);
	if (!decoded) {
		return false;
	}
	out = decoded.decoded;
	return true;
}

struct FilterRecord {
	QString encoded;
	QByteArray rawTl;
	DialogFilter filter;
};

// storedFilters(): decodes the stored blobs, accepts local ids and keeps the
// first of duplicate ids. The original base64 string is kept for rewriting.
QVector<FilterRecord> ReadFilterRecords(const Json &doc) {
	auto records = QVector<FilterRecord>();
	const auto *filters = doc.Find(QStringLiteral("filters"));
	if (!filters || !filters->IsArray()) {
		return records;
	}
	auto ids = QSet<qint32>();
	for (const auto &item : filters->AsArray()) {
		const auto encoded = Json::JavaStringValue(item);
		auto rawTl = QByteArray();
		if (!DecodeBase64(encoded, rawTl)) {
			continue;
		}
		auto filter = ParseDialogFilter(rawTl);
		if (!filter || !IsLocalFolderId(filter->id)) {
			continue;
		}
		if (ids.contains(filter->id)) {
			continue;
		}
		ids.insert(filter->id);
		records.push_back(FilterRecord{ encoded, rawTl, std::move(*filter) });
	}
	return records;
}

Json FiltersJson(const QVector<FilterRecord> &records) {
	auto array = Json::MakeArray();
	for (const auto &record : records) {
		array.Append(Json::MakeString(record.encoded));
	}
	return array;
}

DialogFilter CopyOf(const DialogFilter &source, qint32 localId) {
	auto copy = DialogFilter();
	copy.kind = DialogFilterKind::Dialog;
	copy.id = localId;
	copy.contacts = source.contacts;
	copy.nonContacts = source.nonContacts;
	copy.groups = source.groups;
	copy.broadcasts = source.broadcasts;
	copy.bots = source.bots;
	copy.excludeMuted = source.excludeMuted;
	copy.excludeRead = source.excludeRead;
	copy.excludeArchived = source.excludeArchived;
	copy.titleNoAnimate = source.titleNoAnimate;
	copy.title = source.title;
	copy.titleEntitiesRaw = source.titleEntitiesRaw;
	copy.emoticon = source.emoticon;
	copy.color = source.color;
	copy.pinnedPeers = source.pinnedPeers;
	copy.includePeers = source.includePeers;
	copy.excludePeers = (source.kind == DialogFilterKind::Chatlist)
		? QVector<InputPeer>()
		: source.excludePeers;
	return copy;
}

} // namespace

bool IsLocalFolderId(qint32 filterId) {
	return filterId >= kLocalFolderIdBase;
}

QString FoldersStorageKey(qint64 userId) {
	return QStringLiteral("account_") + QString::number(userId);
}

InputPeer InputPeer::MakeEmpty() {
	return InputPeer{ Kind::Empty, 0, 0 };
}

InputPeer InputPeer::MakeSelf() {
	return InputPeer{ Kind::Self, 0, 0 };
}

InputPeer InputPeer::MakeUser(qint64 userId, qint64 accessHash) {
	return InputPeer{ Kind::User, userId, accessHash };
}

InputPeer InputPeer::MakeChannel(qint64 channelId, qint64 accessHash) {
	return InputPeer{ Kind::Channel, channelId, accessHash };
}

InputPeer InputPeer::MakeChat(qint64 chatId) {
	return InputPeer{ Kind::Chat, chatId, 0 };
}

InputPeer InputPeer::MakeRaw(QByteArray tl) {
	auto result = InputPeer{ Kind::Raw, 0, 0 };
	result.raw = std::move(tl);
	return result;
}

InputPeer InputPeer::FromDialogId(
		qint64 dialogId,
		qint64 accessHash,
		bool isChannel) {
	if (dialogId > 0) {
		return MakeUser(dialogId, accessHash);
	} else if (dialogId < 0) {
		return isChannel
			? MakeChannel(-dialogId, accessHash)
			: MakeChat(-dialogId);
	}
	return MakeEmpty();
}

QByteArray SerializeInputPeer(const InputPeer &peer) {
	auto writer = Writer();
	switch (peer.kind) {
	case InputPeer::Kind::Empty:
		writer.UInt32(kInputPeerEmptyConstructor);
		break;
	case InputPeer::Kind::Self:
		writer.UInt32(kInputPeerSelfConstructor);
		break;
	case InputPeer::Kind::User:
		writer.UInt32(kInputPeerUserConstructor);
		writer.Int64(peer.id);
		writer.Int64(peer.accessHash);
		break;
	case InputPeer::Kind::Channel:
		writer.UInt32(kInputPeerChannelConstructor);
		writer.Int64(peer.id);
		writer.Int64(peer.accessHash);
		break;
	case InputPeer::Kind::Chat:
		writer.UInt32(kInputPeerChatConstructor);
		writer.Int64(peer.id);
		break;
	case InputPeer::Kind::Raw:
		return peer.raw;
	}
	return writer.Data();
}

QByteArray SerializeDialogFilter(const DialogFilter &filter) {
	auto writer = Writer();
	if (filter.kind == DialogFilterKind::Default) {
		writer.UInt32(kDialogFilterDefaultConstructor);
		return writer.Data();
	}
	quint32 flags = filter.extraFlags;
	if (filter.kind == DialogFilterKind::Chatlist) {
		if (filter.emoticon) {
			flags |= kFlag25;
		}
		if (filter.hasMyInvites) {
			flags |= kFlag26;
		}
		if (filter.color) {
			flags |= kFlag27;
		}
		if (filter.titleNoAnimate) {
			flags |= kFlag28;
		}
		writer.UInt32(kDialogFilterChatlistConstructor);
		writer.UInt32(flags);
		writer.Int32(filter.id);
		WriteTitle(writer, filter);
		if (filter.emoticon) {
			writer.TlString(*filter.emoticon);
		}
		if (filter.color) {
			writer.Int32(*filter.color);
		}
		WritePeerVector(writer, filter.pinnedPeers);
		WritePeerVector(writer, filter.includePeers);
		return writer.Data();
	}
	if (filter.contacts) flags |= kFlag0;
	if (filter.nonContacts) flags |= kFlag1;
	if (filter.groups) flags |= kFlag2;
	if (filter.broadcasts) flags |= kFlag3;
	if (filter.bots) flags |= kFlag4;
	if (filter.excludeMuted) flags |= kFlag11;
	if (filter.excludeRead) flags |= kFlag12;
	if (filter.excludeArchived) flags |= kFlag13;
	if (filter.emoticon) flags |= kFlag25;
	if (filter.color) flags |= kFlag27;
	if (filter.titleNoAnimate) flags |= kFlag28;
	writer.UInt32(kDialogFilterConstructor);
	writer.UInt32(flags);
	writer.Int32(filter.id);
	WriteTitle(writer, filter);
	if (filter.emoticon) {
		writer.TlString(*filter.emoticon);
	}
	if (filter.color) {
		writer.Int32(*filter.color);
	}
	WritePeerVector(writer, filter.pinnedPeers);
	WritePeerVector(writer, filter.includePeers);
	WritePeerVector(writer, filter.excludePeers);
	return writer.Data();
}

std::optional<DialogFilter> ParseDialogFilter(const QByteArray &tl) {
	auto reader = Reader(tl);
	qint32 constructor = 0;
	if (!reader.Int32(constructor)) {
		return std::nullopt;
	}
	auto filter = DialogFilter();
	switch (quint32(constructor)) {
	case kDialogFilterDefaultConstructor:
		filter.kind = DialogFilterKind::Default;
		filter.id = 0;
		return filter;
	case kDialogFilterConstructor: {
		quint32 flags = 0;
		if (!reader.UInt32(flags)) {
			return std::nullopt;
		}
		filter.kind = DialogFilterKind::Dialog;
		if (!ParseDialogFilterBody(reader, filter, flags, true, true, true, kDialogKnownBits)
			|| !ParsePeerVector(reader, filter.pinnedPeers)
			|| !ParsePeerVector(reader, filter.includePeers)
			|| !ParsePeerVector(reader, filter.excludePeers)) {
			return std::nullopt;
		}
		return filter;
	}
	case kDialogFilterLayer195Constructor: {
		quint32 flags = 0;
		if (!reader.UInt32(flags)) {
			return std::nullopt;
		}
		filter.kind = DialogFilterKind::Dialog;
		if (!ParseDialogFilterBody(reader, filter, flags, false, true, false, kDialogLayer195KnownBits)
			|| !ParsePeerVector(reader, filter.pinnedPeers)
			|| !ParsePeerVector(reader, filter.includePeers)
			|| !ParsePeerVector(reader, filter.excludePeers)) {
			return std::nullopt;
		}
		return filter;
	}
	case kDialogFilterLayer175Constructor: {
		quint32 flags = 0;
		if (!reader.UInt32(flags)) {
			return std::nullopt;
		}
		filter.kind = DialogFilterKind::Dialog;
		if (!ParseDialogFilterBody(reader, filter, flags, false, false, false, kDialogLayer175KnownBits)
			|| !ParsePeerVector(reader, filter.pinnedPeers)
			|| !ParsePeerVector(reader, filter.includePeers)
			|| !ParsePeerVector(reader, filter.excludePeers)) {
			return std::nullopt;
		}
		return filter;
	}
	case kDialogFilterChatlistConstructor: {
		quint32 flags = 0;
		if (!reader.UInt32(flags)) {
			return std::nullopt;
		}
		filter.kind = DialogFilterKind::Chatlist;
		if (!ParseChatlistBody(reader, filter, flags, true, true, true, kChatlistKnownBits)) {
			return std::nullopt;
		}
		return filter;
	}
	case kDialogFilterChatlistLayer195Constructor: {
		quint32 flags = 0;
		if (!reader.UInt32(flags)) {
			return std::nullopt;
		}
		filter.kind = DialogFilterKind::Chatlist;
		if (!ParseChatlistBody(reader, filter, flags, false, true, false, kChatlistKnownBits)) {
			return std::nullopt;
		}
		return filter;
	}
	case kDialogFilterChatlistLayer175Constructor: {
		quint32 flags = 0;
		if (!reader.UInt32(flags)) {
			return std::nullopt;
		}
		filter.kind = DialogFilterKind::Chatlist;
		if (!ParseChatlistBody(reader, filter, flags, false, false, false, kChatlistKnownBits)) {
			return std::nullopt;
		}
		return filter;
	}
	default:
		return std::nullopt;
	}
}

QString EncodeFolderFilterBlob(const DialogFilter &filter) {
	return QString::fromLatin1(EncodeBase64(SerializeDialogFilter(filter)));
}

std::optional<DialogFilter> DecodeFolderFilterBlob(QStringView base64) {
	auto raw = QByteArray();
	if (!DecodeBase64(base64, raw)) {
		return std::nullopt;
	}
	return ParseDialogFilter(raw);
}

qint32 AllocateLocalFolderId(
		const QSet<qint32> &used,
		const std::function<quint32()> &nextRandom) {
	auto id = qint32(0);
	do {
		quint32 randomValue = 0;
		if (nextRandom) {
			randomValue = nextRandom();
		} else {
			randomValue = QRandomGenerator::global()->bounded(
				quint32(kLocalFolderIdRange));
		}
		id = kLocalFolderIdBase + qint32(randomValue % quint32(kLocalFolderIdRange));
	} while (used.contains(id));
	return id;
}

std::optional<FolderSnapshot> FolderSnapshot::Parse(
		const QByteArray &rawJson,
		QString *error) {
	QString parseError;
	auto parsed = Json::ParseObject(rawJson, &parseError);
	if (!parsed) {
		if (error) {
			*error = parseError;
		}
		return std::nullopt;
	}
	const auto fail = [&](const QString &message) -> std::optional<FolderSnapshot> {
		if (error) {
			*error = message;
		}
		return std::nullopt;
	};
	const auto *filters = parsed->Find(QStringLiteral("filters"));
	if (!filters) {
		return fail(QStringLiteral("missing filters"));
	} else if (!filters->IsArray()) {
		return fail(QStringLiteral("filters must be an array"));
	}
	auto ids = QSet<qint32>();
	for (const auto &item : filters->AsArray()) {
		if (!item.IsString()) {
			return fail(QStringLiteral("filter record must be a string"));
		}
		auto decoded = DecodeFolderFilterBlob(item.AsString());
		if (!decoded) {
			return fail(QStringLiteral("invalid filter record"));
		} else if (!IsLocalFolderId(decoded->id)) {
			return fail(QStringLiteral("non-local filter record"));
		} else if (ids.contains(decoded->id)) {
			return fail(QStringLiteral("duplicate filter id"));
		}
		ids.insert(decoded->id);
	}
	if (const auto *order = parsed->Find(QStringLiteral("order"))) {
		if (!order->IsArray()) {
			return fail(QStringLiteral("order must be an array"));
		}
		for (const auto &item : order->AsArray()) {
			const auto id = item.TryInt32();
			if (!id || *id < 0) {
				return fail(QStringLiteral("invalid order entry"));
			}
		}
	}
	if (const auto *copied = parsed->Find(QStringLiteral("copied"))) {
		if (!copied->IsObject()) {
			return fail(QStringLiteral("copied must be an object"));
		}
		for (const auto &member : copied->AsObject()) {
			const auto id = member.second.TryInt32();
			if (!id || !IsLocalFolderId(*id)) {
				return fail(QStringLiteral("invalid copied entry"));
			}
		}
	}
	auto snapshot = FolderSnapshot();
	snapshot.doc_ = std::move(*parsed);
	snapshot.original_ = rawJson;
	return snapshot;
}

FolderSnapshot FolderSnapshot::Empty() {
	auto snapshot = FolderSnapshot();
	snapshot.doc_ = Json::MakeObject();
	snapshot.doc_.Insert(QStringLiteral("filters"), Json::MakeArray());
	snapshot.dirty_ = true;
	return snapshot;
}

QByteArray FolderSnapshot::ToJson() const {
	if (!dirty_) {
		return original_;
	}
	return doc_.ToJson();
}

QString FolderSnapshot::ToJsonString() const {
	return QString::fromUtf8(ToJson());
}

QVector<DialogFilter> FolderSnapshot::StoredFilters() const {
	auto result = QVector<DialogFilter>();
	for (const auto &record : ReadFilterRecords(doc_)) {
		result.push_back(record.filter);
	}
	return result;
}

QVector<qint32> FolderSnapshot::Order() const {
	auto result = QVector<qint32>();
	const auto *order = doc_.Find(QStringLiteral("order"));
	if (!order || !order->IsArray()) {
		return result;
	}
	for (const auto &item : order->AsArray()) {
		result.push_back(item.TryInt32().value_or(0));
	}
	return result;
}

QVector<QPair<QString, qint32>> FolderSnapshot::Copied() const {
	auto result = QVector<QPair<QString, qint32>>();
	const auto *copied = doc_.Find(QStringLiteral("copied"));
	if (!copied || !copied->IsObject()) {
		return result;
	}
	for (const auto &member : copied->AsObject()) {
		result.push_back({ member.first, member.second.TryInt32().value_or(0) });
	}
	return result;
}

qint32 FolderSnapshot::CopiedId(
		const QString &telegramFolderId,
		qint32 fallback) const {
	const auto *copied = doc_.Find(QStringLiteral("copied"));
	if (!copied || !copied->IsObject()) {
		return fallback;
	}
	const auto *value = copied->Find(telegramFolderId);
	return value ? value->TryInt32().value_or(fallback) : fallback;
}

void PreserveRawPeers(const DialogFilter &stored, DialogFilter &updated) {
	if (stored.id != updated.id) {
		return;
	}
	const auto preserve = [](const QVector<InputPeer> &from,
			QVector<InputPeer> &to) {
		for (const auto &peer : from) {
			if (peer.kind != InputPeer::Kind::Raw) {
				continue;
			}
			const auto found = std::any_of(
				to.begin(),
				to.end(),
				[&](const InputPeer &existing) {
					return existing == peer;
				});
			if (!found) {
				to.push_back(peer);
			}
		}
	};
	preserve(stored.pinnedPeers, updated.pinnedPeers);
	preserve(stored.includePeers, updated.includePeers);
	preserve(stored.excludePeers, updated.excludePeers);
}

bool FolderSnapshot::SetFilter(const DialogFilter &filter) {
	if (!IsLocalFolderId(filter.id)) {
		return false;
	}
	auto records = ReadFilterRecords(doc_);
	auto index = -1;
	for (auto i = 0; i < records.size(); ++i) {
		if (records[i].filter.id == filter.id) {
			index = int(i);
			break;
		}
	}
	const auto raw = SerializeDialogFilter(filter);
	if (!ParseDialogFilter(raw)) {
		return false;
	}
	const auto encoded = QString::fromLatin1(EncodeBase64(raw));
	if (index >= 0) {
		records[index] = FilterRecord{ encoded, raw, filter };
	} else {
		records.push_back(FilterRecord{ encoded, raw, filter });
	}
	doc_.Insert(QStringLiteral("filters"), FiltersJson(records));
	dirty_ = true;
	return true;
}

bool FolderSnapshot::RemoveFilter(qint32 id) {
	auto records = ReadFilterRecords(doc_);
	for (auto i = records.begin(); i != records.end();) {
		if (i->filter.id == id) {
			i = records.erase(i);
		} else {
			++i;
		}
	}
	doc_.Insert(QStringLiteral("filters"), FiltersJson(records));
	if (auto *copied = doc_.Find(QStringLiteral("copied"));
		copied && copied->IsObject()) {
		auto kept = Json::MakeObject();
		for (const auto &member : copied->AsObject()) {
			if (member.second.TryInt32().value_or(0) != id) {
				kept.Insert(member.first, member.second);
			}
		}
		doc_.Insert(QStringLiteral("copied"), std::move(kept));
	}
	dirty_ = true;
	return true;
}

void FolderSnapshot::SetOrder(const QVector<qint32> &order) {
	auto array = Json::MakeArray();
	for (const auto id : order) {
		array.Append(Json::MakeInt(id));
	}
	doc_.Insert(QStringLiteral("order"), std::move(array));
	dirty_ = true;
}

int FolderSnapshot::CopyFromRemote(
		const QVector<DialogFilter> &remote,
		const std::function<qint32(const QSet<qint32> &)> &allocate) {
	auto records = ReadFilterRecords(doc_);
	auto copied = Json::MakeObject();
	if (const auto *existing = doc_.Find(QStringLiteral("copied"));
		existing && existing->IsObject()) {
		copied = *existing;
	}
	auto used = QSet<qint32>();
	for (const auto &record : records) {
		used.insert(record.filter.id);
	}
	for (const auto &member : copied.AsObject()) {
		if (const auto value = member.second.TryInt32();
			value && IsLocalFolderId(*value)) {
			used.insert(*value);
		}
	}
	auto count = 0;
	for (const auto &filter : remote) {
		if (filter.IsDefault() || IsLocalFolderId(filter.id)) {
			continue;
		}
		const auto key = QString::number(filter.id);
		auto localId = qint32(0);
		if (const auto *entry = copied.Find(key)) {
			localId = entry->TryInt32().value_or(0);
		}
		auto index = -1;
		for (auto i = 0; i < records.size(); ++i) {
			if (records[i].filter.id == localId) {
				index = int(i);
				break;
			}
		}
		if (index < 0) {
			localId = allocate ? allocate(used) : AllocateLocalFolderId(used);
			used.insert(localId);
		}
		auto copy = CopyOf(filter, localId);
		const auto raw = SerializeDialogFilter(copy);
		if (!ParseDialogFilter(raw)) {
			continue;
		}
		const auto encoded = QString::fromLatin1(EncodeBase64(raw));
		const auto record = FilterRecord{ encoded, raw, std::move(copy) };
		if (index >= 0) {
			records[index] = record;
		} else {
			records.push_back(record);
		}
		copied.Insert(key, Json::MakeInt(localId));
		++count;
	}
	doc_.Insert(QStringLiteral("filters"), FiltersJson(records));
	doc_.Insert(QStringLiteral("copied"), std::move(copied));
	dirty_ = true;
	return count;
}

QVector<DialogFilter> MergeFolders(
		const FolderSnapshot &stored,
		const QVector<DialogFilter> &remote,
		bool localOnly) {
	const auto idOf = [](const DialogFilter &filter) {
		return filter.IsDefault() ? qint32(0) : filter.id;
	};
	auto remoteIds = QSet<qint32>();
	auto telegramRemote = QVector<DialogFilter>();
	auto defaultFilter = std::optional<DialogFilter>();
	for (const auto &filter : remote) {
		const auto id = idOf(filter);
		if (localOnly && id == 0) {
			if (!defaultFilter) {
				defaultFilter = filter;
			}
		} else {
			remoteIds.insert(id);
			telegramRemote.push_back(filter);
		}
	}
	auto locals = QVector<DialogFilter>();
	auto localIds = QSet<qint32>();
	for (const auto &filter : stored.StoredFilters()) {
		const auto id = idOf(filter);
		if (remoteIds.contains(id) || localIds.contains(id)) {
			continue;
		}
		localIds.insert(id);
		locals.push_back(filter);
	}
	const auto order = stored.Order();
	if (order.isEmpty() || (remote.isEmpty() && locals.isEmpty())) {
		auto result = remote;
		result += locals;
		return result;
	}
	enum class SlotKind {
		Remote,
		Local,
		Default,
	};
	struct Slot {
		SlotKind kind = SlotKind::Remote;
		qint32 localId = 0;
	};
	auto layout = QVector<Slot>();
	auto seen = QSet<qint32>();
	for (const auto id : order) {
		if (seen.contains(id)) {
			continue;
		}
		seen.insert(id);
		if (localOnly && id == 0) {
			layout.push_back({ SlotKind::Default, 0 });
		} else if (localIds.contains(id)) {
			layout.push_back({ SlotKind::Local, id });
		} else if (remoteIds.contains(id)) {
			layout.push_back({ SlotKind::Remote, 0 });
		}
	}
	auto result = QVector<DialogFilter>();
	result.reserve(remote.size() + locals.size());
	auto nextRemote = qsizetype(0);
	auto emittedLocals = QSet<qint32>();
	auto emittedDefault = false;
	for (const auto &slot : layout) {
		if (slot.kind == SlotKind::Remote) {
			if (nextRemote < telegramRemote.size()) {
				result.push_back(telegramRemote[nextRemote++]);
			}
		} else if (slot.kind == SlotKind::Default) {
			if (defaultFilter) {
				result.push_back(*defaultFilter);
			} else {
				auto fallback = DialogFilter();
				fallback.kind = DialogFilterKind::Default;
				result.push_back(fallback);
			}
			emittedDefault = true;
		} else {
			for (const auto &local : locals) {
				if (local.id == slot.localId) {
					result.push_back(local);
					emittedLocals.insert(local.id);
					break;
				}
			}
		}
	}
	while (nextRemote < telegramRemote.size()) {
		result.push_back(telegramRemote[nextRemote++]);
	}
	for (const auto &local : locals) {
		if (!emittedLocals.contains(local.id)) {
			result.push_back(local);
		}
	}
	if (localOnly && !emittedDefault && defaultFilter) {
		result.insert(result.begin(), *defaultFilter);
	}
	return result;
}

QVector<DialogFilter> VisibleFolders(
		const QVector<DialogFilter> &filters,
		bool onlyLocal) {
	if (!onlyLocal) {
		return filters;
	}
	auto result = QVector<DialogFilter>();
	result.reserve(filters.size());
	for (const auto &filter : filters) {
		if (filter.IsDefault() || IsLocalFolderId(filter.id)) {
			result.push_back(filter);
		}
	}
	return result;
}

std::optional<QVector<qint32>> ReorderDisplayFolders(
		const QVector<qint32> &fullIds,
		const QVector<qint32> &visibleIds,
		const QVector<qint32> &newVisibleOrder) {
	if (visibleIds.size() != newVisibleOrder.size()) {
		return std::nullopt;
	}
	auto visible = QSet<qint32>();
	for (const auto id : visibleIds) {
		if (visible.contains(id)) {
			return std::nullopt;
		}
		visible.insert(id);
	}
	auto ordered = QSet<qint32>();
	for (const auto id : newVisibleOrder) {
		if (!visible.contains(id) || ordered.contains(id)) {
			return std::nullopt;
		}
		ordered.insert(id);
	}
	auto result = fullIds;
	auto seenVisible = QSet<qint32>();
	auto next = qsizetype(0);
	for (auto i = qsizetype(0); i != result.size(); ++i) {
		const auto id = fullIds[i];
		if (!visible.contains(id)) {
			continue;
		}
		if (seenVisible.contains(id)
			|| next >= newVisibleOrder.size()) {
			return std::nullopt;
		}
		seenVisible.insert(id);
		result[i] = newVisibleOrder[next++];
	}
	if (next != newVisibleOrder.size()) {
		return std::nullopt;
	}
	return result;
}

QVector<qint32> TelegramFolderOrder(const QVector<qint32> &fullOrder) {
	auto result = QVector<qint32>();
	result.reserve(fullOrder.size());
	for (const auto id : fullOrder) {
		if (!IsLocalFolderId(id)) {
			result.push_back(id);
		}
	}
	return result;
}

int TelegramFolderCount(const QVector<DialogFilter> &filters) {
	auto count = 0;
	for (const auto &filter : filters) {
		if (!IsLocalFolderId(filter.id)) {
			++count;
		}
	}
	return count;
}

} // namespace Nagram::Ngs
