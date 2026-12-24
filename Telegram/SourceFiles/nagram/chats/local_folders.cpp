#include "nagram/chats/local_folders.h"
#include "nagram/chats/local_folder_adapters.h"

#include "api/api_text_entities.h"
#include "nagram/chats/options.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_chat_filters.h"
#include "data/data_peer.h"
#include "data/data_premium_limits.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "main/main_session.h"
#include "ui/text/text_entity.h"
#include "logs.h"

#include <cstring>

namespace Nagram::Chats {
namespace {

[[nodiscard]] QVector<MTPMessageEntity> ParseRawTitleEntities(
		const QVector<QByteArray> &raw) {
	auto result = QVector<MTPMessageEntity>();
	result.reserve(raw.size());
	for (const auto &bytes : raw) {
		if (bytes.isEmpty() || (bytes.size() % sizeof(mtpPrime))) {
			continue;
		}
		auto buffer = mtpBuffer();
		buffer.resize(bytes.size() / sizeof(mtpPrime));
		memcpy(buffer.data(), bytes.constData(), bytes.size());
		const auto *from = buffer.constData();
		const auto end = from + buffer.size();
		auto entity = MTPMessageEntity();
		if (entity.read(from, end) && from == end) {
			result.push_back(std::move(entity));
		}
	}
	return result;
}

[[nodiscard]] QVector<QByteArray> SerializeTitleEntities(
		not_null<Main::Session*> session,
		const EntitiesInText &entities) {
	const auto mtp = Api::EntitiesToMTP(
		session,
		entities,
		Api::ConvertOption::SkipLocal);
	auto result = QVector<QByteArray>();
	result.reserve(mtp.v.size());
	for (const auto &entity : mtp.v) {
		auto buffer = mtpBuffer();
		entity.write(buffer);
		result.push_back(QByteArray(
			reinterpret_cast<const char *>(buffer.constData()),
			buffer.size() * sizeof(mtpPrime)));
	}
	return result;
}

} // namespace

void RegisterLocalFolderOptions(Registry &registry) {
	Expects(registry.Add(kFoldersSnapshot));
	Expects(registry.Add(kNagramFolders));
	Expects(registry.Add(kShowOnlyNagramFolders));
}

bool IsLocalFolder(FilterId id) {
	return id >= Ngs::kLocalFolderIdBase;
}

bool CreatesLocalFolders() {
	return ForDevice().Get(kNagramFolders)
		|| ForDevice().Get(kShowOnlyNagramFolders);
}

bool OnlyLocalFolders() {
	return ForDevice().Get(kShowOnlyNagramFolders);
}

SnapshotRead ReadSnapshot(not_null<Main::Session*> session) {
	auto result = SnapshotRead();
	auto &options = ForAccount(session);
	const auto [state, value] = options.Read(kFoldersSnapshot);
	if (state == Options::ReadState::Absent) {
		return result;
	} else if (state == Options::ReadState::Invalid) {
		result.status = SnapshotStatus::Invalid;
		result.raw = options.Raw(kFoldersSnapshot);
		return result;
	}
	result.raw = value;
	auto parsed = Ngs::FolderSnapshot::Parse(value);
	if (!parsed) {
		result.status = SnapshotStatus::Invalid;
		return result;
	}
	result.status = SnapshotStatus::Valid;
	result.snapshot = std::move(*parsed);
	return result;
}

QByteArray RawSnapshot(not_null<Main::Session*> session) {
	return ForAccount(session).Raw(kFoldersSnapshot);
}

std::optional<Ngs::FolderSnapshot> LoadStoredSnapshot(
		not_null<Main::Session*> session) {
	return ReadSnapshot(session).snapshot;
}

bool SaveSnapshot(
		not_null<Main::Session*> session,
		const Ngs::FolderSnapshot &snapshot) {
	const auto result = ForAccount(session).Set(
		kFoldersSnapshot,
		snapshot.ToJson());
	if (!result) {
		LOG(("Nagram folders: failed to store snapshot."));
	}
	return result;
}

bool SetRawSnapshot(
		not_null<Main::Session*> session,
		const QByteArray &raw) {
	if (raw.isEmpty()) {
		ClearSnapshot(session);
		return true;
	}
	const auto parsed = Ngs::FolderSnapshot::Parse(raw);
	if (!parsed) {
		return false;
	}
	const auto result = ForAccount(session).Set(kFoldersSnapshot, raw);
	return result;
}

void ClearSnapshot(not_null<Main::Session*> session) {
	if (!ForAccount(session).Set(kFoldersSnapshot, QByteArray())) {
		LOG(("Nagram folders: failed to clear snapshot."));
	}
}

FilterId NewLocalFolderId(
		not_null<Main::Session*> session,
		const QSet<qint32> &extraUsed) {
	auto used = extraUsed;
	if (const auto snapshot = LoadStoredSnapshot(session)) {
		for (const auto &filter : snapshot->StoredFilters()) {
			used.insert(filter.id);
		}
		for (const auto &entry : snapshot->Copied()) {
			if (entry.second >= Ngs::kLocalFolderIdBase) {
				used.insert(entry.second);
			}
		}
	}
	for (const auto &filter : session->data().chatsFilters().list()) {
		used.insert(filter.id());
	}
	return Ngs::AllocateLocalFolderId(used);
}

Data::ChatFilter ToDataFilter(
		not_null<Main::Session*> session,
		const Ngs::DialogFilter &filter) {
	using Flag = Data::ChatFilter::Flag;
	using Flags = Data::ChatFilter::Flags;

	auto data = &session->data();
	auto historyFor = [&](const Ngs::InputPeer &peer) -> History* {
		auto *raw = (PeerData*)nullptr;
		const auto target = ToTargetPeer(peer);
		switch (target.kind) {
		case TargetPeerKind::User: {
			const auto user = data->user(UserId(target.id));
			user->setAccessHash(target.accessHash);
			raw = user;
		} break;
		case TargetPeerKind::Channel: {
			const auto channel = data->channel(ChannelId(target.id));
			channel->setAccessHash(target.accessHash);
			raw = channel;
		} break;
		case TargetPeerKind::Chat: {
			raw = data->chat(ChatId(target.id));
		} break;
		case TargetPeerKind::Self:
			raw = session->user().get();
			break;
		case TargetPeerKind::None:
			return nullptr;
		}
		return raw ? data->history(raw).get() : nullptr;
	};
	auto always = base::flat_set<not_null<History*>>();
	auto pinned = std::vector<not_null<History*>>();
	for (const auto &peer : filter.pinnedPeers) {
		if (const auto history = historyFor(peer)) {
			always.insert(history);
			pinned.push_back(history);
		}
	}
	for (const auto &peer : filter.includePeers) {
		if (const auto history = historyFor(peer)) {
			if (!ranges::contains(pinned, not_null<History*>(history))) {
				always.insert(history);
			}
		}
	}
	auto never = base::flat_set<not_null<History*>>();
	for (const auto &peer : filter.excludePeers) {
		if (const auto history = historyFor(peer)) {
			never.insert(history);
		}
	}
	auto flags = Flags();
	if (filter.contacts) flags |= Flag::Contacts;
	if (filter.nonContacts) flags |= Flag::NonContacts;
	if (filter.groups) flags |= Flag::Groups;
	if (filter.broadcasts) flags |= Flag::Channels;
	if (filter.bots) flags |= Flag::Bots;
	if (filter.excludeMuted) flags |= Flag::NoMuted;
	if (filter.excludeRead) flags |= Flag::NoRead;
	if (filter.excludeArchived) flags |= Flag::NoArchived;
	if (filter.kind == Ngs::DialogFilterKind::Chatlist) {
		flags |= Flag::Chatlist;
	}
	if (filter.hasMyInvites) flags |= Flag::HasMyLinks;
	auto color = std::optional<uint8>();
	if (filter.color) {
		color = static_cast<uint8>(*filter.color);
	}
	return Data::ChatFilter(
		filter.id,
		{
			TextWithEntities{
				filter.title,
				Api::EntitiesFromMTP(
					session,
					ParseRawTitleEntities(filter.titleEntitiesRaw)),
			},
			filter.titleNoAnimate,
		},
		filter.emoticon.value_or(QString()),
		color,
		flags,
		std::move(always),
		std::move(pinned),
		std::move(never));
}

Ngs::DialogFilter ToNgsFilter(
		not_null<Main::Session*> session,
		const Data::ChatFilter &filter) {
	using Flag = Data::ChatFilter::Flag;
	auto result = Ngs::DialogFilter();
	result.kind = Ngs::DialogFilterKind::Dialog;
	result.id = filter.id();
	result.title = filter.titleText().text;
	result.titleEntitiesRaw = SerializeTitleEntities(
		session,
		filter.titleText().entities);
	const auto flags = filter.flags();
	result.contacts = !!(flags & Flag::Contacts);
	result.nonContacts = !!(flags & Flag::NonContacts);
	result.groups = !!(flags & Flag::Groups);
	result.broadcasts = !!(flags & Flag::Channels);
	result.bots = !!(flags & Flag::Bots);
	result.excludeMuted = !!(flags & Flag::NoMuted);
	result.excludeRead = !!(flags & Flag::NoRead);
	result.excludeArchived = !!(flags & Flag::NoArchived);
	result.titleNoAnimate = !!(flags & Flag::StaticTitle);
	const auto iconEmoji = filter.iconEmoji();
	if (!iconEmoji.isEmpty()) {
		result.emoticon = iconEmoji;
	}
	if (const auto color = filter.colorIndex()) {
		result.color = qint32(*color);
	}
	const auto convert = [&](const MTPInputPeer &input) -> Ngs::InputPeer {
		auto source = SourcePeer();
		input.match(
			[&](const MTPDinputPeerUser &data) {
				source.kind = SourcePeerKind::User;
				source.id = data.vuser_id().v;
				source.accessHash = data.vaccess_hash().v;
			},
			[&](const MTPDinputPeerChat &data) {
				source.kind = SourcePeerKind::Chat;
				source.id = data.vchat_id().v;
			},
			[&](const MTPDinputPeerChannel &data) {
				source.kind = SourcePeerKind::Channel;
				source.id = data.vchannel_id().v;
				source.accessHash = data.vaccess_hash().v;
			},
			[&](const MTPDinputPeerSelf &) {
				source.kind = SourcePeerKind::Self;
			},
			[&](const auto &) {
				source.kind = SourcePeerKind::Other;
			});
		return ToNgsInputPeer(
			source,
			qint64(session->userId().bare),
			session->user()->accessHash());
	};
	const auto isPinned = [&](not_null<History*> history) {
		return ranges::contains(filter.pinned(), history);
	};
	for (const auto &history : filter.pinned()) {
		const auto peer = convert(history->peer->input());
		if (peer.kind != Ngs::InputPeer::Kind::Empty) {
			result.pinnedPeers.push_back(peer);
		}
	}
	for (const auto &history : filter.always()) {
		if (isPinned(history)) {
			continue;
		}
		const auto peer = convert(history->peer->input());
		if (peer.kind != Ngs::InputPeer::Kind::Empty) {
			result.includePeers.push_back(peer);
		}
	}
	for (const auto &history : filter.never()) {
		const auto peer = convert(history->peer->input());
		if (peer.kind != Ngs::InputPeer::Kind::Empty) {
			result.excludePeers.push_back(peer);
		}
	}
	return result;
}

bool PersistLocalFilter(
		not_null<Main::Session*> session,
		const Data::ChatFilter &filter) {
	if (!IsLocalFolder(filter.id())) {
		return false;
	}
	auto loaded = ReadSnapshot(session);
	if (loaded.status == SnapshotStatus::Invalid) {
		LOG(("Nagram folders: refusing to overwrite invalid snapshot."));
		return false;
	}
	auto snapshot = loaded.snapshot
		? std::move(*loaded.snapshot)
		: Ngs::FolderSnapshot::Empty();
	auto converted = ToNgsFilter(session, filter);
	for (const auto &stored : snapshot.StoredFilters()) {
		if (stored.id == converted.id) {
			Ngs::PreserveRawPeers(stored, converted);
			break;
		}
	}
	if (!snapshot.SetFilter(converted)) {
		return false;
	}
	return SaveSnapshot(session, snapshot);
}

bool RemoveLocalFilter(
		not_null<Main::Session*> session,
		FilterId id) {
	if (!IsLocalFolder(id)) {
		return false;
	}
	auto loaded = ReadSnapshot(session);
	if (loaded.status == SnapshotStatus::Invalid) {
		LOG(("Nagram folders: refusing to overwrite invalid snapshot."));
		return false;
	} else if (!loaded.snapshot) {
		return true;
	}
	loaded.snapshot->RemoveFilter(id);
	return SaveSnapshot(session, *loaded.snapshot);
}

int CopyTelegramFolders(not_null<Main::Session*> session) {
	auto loaded = ReadSnapshot(session);
	if (loaded.status == SnapshotStatus::Invalid) {
		LOG(("Nagram folders: refusing to overwrite invalid snapshot."));
		return 0;
	}
	const auto &list = session->data().chatsFilters().list();
	auto remote = QVector<Ngs::DialogFilter>();
	for (const auto &filter : list) {
		if (!filter.id() || IsLocalFolder(filter.id())) {
			continue;
		}
		remote.push_back(ToNgsFilter(session, filter));
	}
	if (remote.isEmpty()) {
		return 0;
	}
	auto snapshot = loaded.snapshot
		? std::move(*loaded.snapshot)
		: Ngs::FolderSnapshot::Empty();
	const auto count = snapshot.CopyFromRemote(remote);
	if (!SaveSnapshot(session, snapshot)) {
		return 0;
	}
	session->data().chatsFilters().refreshLocalFolders();
	return count;
}

int TelegramFolderAllowance(not_null<Main::Session*> session) {
	const auto limit = Data::PremiumLimits(session).dialogFiltersCurrent();
	return limit + (session->data().chatsFilters().allChatsHidden() ? 0 : 1);
}

std::vector<bool> LockedFolders(
		const std::vector<Data::ChatFilter> &list,
		int allowance) {
	auto result = std::vector<bool>(list.size(), false);
	auto seen = 0;
	for (auto i = size_t(0); i != list.size(); ++i) {
		const auto id = list[i].id();
		if (IsLocalFolder(id)) {
			continue;
		}
		if (seen >= allowance) {
			result[i] = true;
		}
		++seen;
	}
	return result;
}

} // namespace Nagram::Chats
