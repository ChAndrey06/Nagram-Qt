#include "nagram/chats/local_folder_adapters.h"
#include "nagram/core/cloud_storage_values.h"
#include "nagram/ngs/folders.h"
#include "nagram/ngs/json.h"
#include "nagram/ngs/settings.h"
#include "nagram/ngs/transport.h"
#include "nagram/ngs_sync/operation_tracker.h"
#include "nagram/ngs_sync/bot_head_storage.h"

#include <iostream>
#include <stdexcept>

namespace {

void Require(bool condition, const char *message) {
	if (!condition) {
		throw std::runtime_error(message);
	}
}

void AppendU32(QByteArray &out, quint32 value) {
	for (auto i = 0; i != 4; ++i) {
		out.append(char((value >> (i * 8)) & 0xFF));
	}
}

void AppendI32(QByteArray &out, qint32 value) {
	AppendU32(out, quint32(value));
}

void AppendI64(QByteArray &out, qint64 value) {
	const auto bits = quint64(value);
	for (auto i = 0; i != 8; ++i) {
		out.append(char((bits >> (i * 8)) & 0xFF));
	}
}

QByteArray InputMentionEntity(qint64 selfAccessHash) {
	auto out = QByteArray();
	AppendU32(out, 0x208e68c9); // inputMessageEntityMentionName
	AppendI32(out, 0);
	AppendI32(out, 1);
	AppendU32(out, 0xf21158c6); // inputUser
	AppendI64(out, 777);
	AppendI64(out, selfAccessHash);
	return out;
}

} // namespace

void TestNgs() {
	using namespace Nagram;
	using namespace Nagram::Ngs;

	// A corrupt or partial snapshot must never replace stored folders.
	Require(!FolderSnapshot::Parse("{}").has_value(),
		"empty snapshot object accepted as folders");
	Require(!FolderSnapshot::Parse(R"({"filters":["bad"]})").has_value(),
		"invalid folder record accepted");
	auto snapshot = FolderSnapshot::Parse(R"({"filters":[]})");
	Require(snapshot.has_value(), "valid empty snapshot rejected");

	auto filter = DialogFilter();
	filter.id = 1000001;
	filter.kind = DialogFilterKind::Dialog;
	filter.title = QString::fromUtf8("Saved 😀");
	filter.includePeers = { InputPeer::MakeSelf() };
	Require(snapshot->SetFilter(filter), "local folder rejected");
	const auto parsed = FolderSnapshot::Parse(snapshot->ToJson());
	Require(parsed.has_value()
		&& parsed->StoredFilters().size() == 1
		&& parsed->StoredFilters()[0].includePeers
			== QVector<InputPeer>({ InputPeer::MakeSelf() }),
		"local folder with Saved Messages did not round-trip");

	// Mixed reordering keeps hidden Telegram folder slots in place.
	const auto reordered = ReorderDisplayFolders(
		QVector<qint32>{ 0, 2, 1000001, 3, 1000002 },
		QVector<qint32>{ 0, 1000001, 1000002 },
		QVector<qint32>{ 1000002, 0, 1000001 });
	Require(reordered
		&& *reordered == QVector<qint32>{ 1000002, 2, 0, 3, 1000001 },
		"mixed folder reordering changed hidden slots");
	Require(!ReorderDisplayFolders(
		QVector<qint32>{ 0, 2, 1000001 },
		QVector<qint32>{ 0, 1000001 },
		QVector<qint32>{ 0, 2 }),
		"reordering accepted a hidden id in the visible order");

	Require(
		TelegramFolderOrder({ 0, 1000001, 2, 1000002, 3 })
			== QVector<qint32>({ 0, 2, 3 }),
		"Telegram folder order kept local folder ids");

	auto changes = DesktopChanges();
	changes.folders = DesktopChanges::FolderAction::SetSnapshot;
	changes.folderSnapshot = QStringLiteral("{}");
	Require(MergeForUpload(std::nullopt, changes).error
			== SettingsError::BadFolders,
		"merge accepted a corrupt folder snapshot");
	changes.folderSnapshot = snapshot->ToJsonString();
	Require(MergeForUpload(std::nullopt, changes).Ok(),
		"merge rejected a valid folder snapshot");

	// Production MTP peer adapter: self maps to positive InputPeerUser like
	// Android storage expects, other peers map by type.
	{
		using namespace Nagram::Chats;
		auto self = SourcePeer();
		self.kind = SourcePeerKind::Self;
		Require(ToNgsInputPeer(self, 777, 888)
				== InputPeer::MakeUser(777, 888),
			"self peer adapter mismatch");
		auto user = SourcePeer{ SourcePeerKind::User, 10, 20 };
		Require(ToNgsInputPeer(user, 777, 888)
				== InputPeer::MakeUser(10, 20),
			"user peer adapter mismatch");
		auto chat = SourcePeer{ SourcePeerKind::Chat, 30, 0 };
		Require(ToNgsInputPeer(chat, 777, 888)
				== InputPeer::MakeChat(30),
			"chat peer adapter mismatch");
		auto channel = SourcePeer{ SourcePeerKind::Channel, 40, 50 };
		Require(ToNgsInputPeer(channel, 777, 888)
				== InputPeer::MakeChannel(40, 50),
			"channel peer adapter mismatch");
		Require(ToNgsInputPeer(SourcePeer(), 777, 888)
				== InputPeer::MakeEmpty(),
			"unknown peer adapter mismatch");
		const auto targetSelf = ToTargetPeer(InputPeer::MakeSelf());
		Require(targetSelf.kind == TargetPeerKind::Self,
			"target self adapter mismatch");
		const auto targetChannel = ToTargetPeer(InputPeer::MakeChannel(40, 50));
		Require(targetChannel.kind == TargetPeerKind::Channel
				&& targetChannel.id == 40
				&& targetChannel.accessHash == 50,
			"target channel adapter mismatch");
		const auto targetEmpty = ToTargetPeer(InputPeer::MakeEmpty());
		Require(targetEmpty.kind == TargetPeerKind::None,
			"target empty adapter mismatch");
	}

	// Production title adapter emits inputMessageEntityMentionName; it must
	// round-trip through the strict codec and reject an invalid InputUser.
	{
		auto withMention = filter;
		withMention.id = 1000002;
		withMention.titleEntitiesRaw = { InputMentionEntity(888) };
		auto mentionSnapshot = FolderSnapshot::Empty();
		Require(mentionSnapshot.SetFilter(withMention),
			"mention entity folder rejected");
		const auto reparsed = FolderSnapshot::Parse(mentionSnapshot.ToJson());
		Require(reparsed
				&& reparsed->StoredFilters().size() == 1
				&& reparsed->StoredFilters()[0].titleEntitiesRaw
					== withMention.titleEntitiesRaw,
			"mention entity folder vanished on reload");

		auto bad = withMention;
		auto badEntity = QByteArray();
		AppendU32(badEntity, 0x208e68c9);
		AppendI32(badEntity, 0);
		AppendI32(badEntity, 1);
		AppendU32(badEntity, 0xdeadbeef);
		bad.titleEntitiesRaw = { badEntity };
		auto badSnapshot = FolderSnapshot::Empty();
		Require(!badSnapshot.SetFilter(bad),
			"unsupported title entity was persisted");
	}

	// In-flight operation cancellation: callbacks stop being active after
	// cancel and a stale operation cannot finish a newer one.
	{
		using namespace Nagram::NgsSync;
		struct State : OperationStateBase {
		};
		auto tracker = OperationTracker<State>();
		const auto first = tracker.begin();
		tracker.trackRequest(first, 101);
		tracker.trackRequest(first, 102);
		tracker.untrackRequest(first, 101);
		Require(tracker.busy() && tracker.active(first),
			"operation not active after begin");
		const auto cancelledIds = tracker.cancelWithRequests();
		const auto cancelled = first;
		Require(cancelledIds == std::vector<int>({ 102 })
				&& cancelled == first
				&& cancelled->cancelled
				&& cancelled->requests.empty()
				&& !tracker.busy()
				&& !tracker.active(first)
				&& !tracker.finish(first),
			"cancel did not stop operation or in-flight requests");
		const auto second = tracker.begin();
		Require(tracker.active(second) && !tracker.active(first),
			"new operation inherited cancelled state");
		Require(!tracker.finish(first) && tracker.active(second),
			"stale operation finished a newer one");
		Require(tracker.finish(second) && !tracker.busy()
				&& !tracker.active(second),
			"operation did not finish");
	}

	// Storage boundary preserves absent vs invalid values.
	{
		auto values = CloudStorageValues();
		Require(ParseCloudStorageValues(
				R"({"s":"text","n":12,"o":null})",
				{ "s", "missing", "n", "o" },
				values),
			"storage JSON object rejected");
		Require(values["s"].state == CloudStorageValue::State::String
				&& values["s"].value == QStringLiteral("text"),
			"storage string value lost");
		Require(values["missing"].state == CloudStorageValue::State::Missing,
			"missing storage value misread");
		Require(values["n"].state == CloudStorageValue::State::Invalid
				&& values["o"].state == CloudStorageValue::State::Invalid,
			"invalid storage value collapsed to missing");
		Require(!ParseCloudStorageValues("[]", { "k" }, values),
			"non-object storage response accepted");
	}

	// Fresh bot destination: missing storage key is allowed; empty non-string
	// and malformed heads are rejected before merging.
	{
		using namespace Nagram::NgsSync;
		auto values = CloudStorageValues();
		values.insert(
			BotHeadKey(),
			{ CloudStorageValue::State::Missing, {} });
		const auto fresh = ProbeStoredBotHead(values);
		Require(fresh.status == StoredBotHead::Missing,
			"fresh bot destination treated as damaged");

		values.insert(
			BotHeadKey(),
			{ CloudStorageValue::State::String, {} });
		Require(ProbeStoredBotHead(values).status == StoredBotHead::Empty,
			"present empty bot head treated as absent");

		values.insert(
			BotHeadKey(),
			{ CloudStorageValue::State::Invalid, {} });
		Require(ProbeStoredBotHead(values).status == StoredBotHead::Invalid,
			"present non-string bot head accepted");

		values.insert(
			BotHeadKey(),
			{ CloudStorageValue::State::String, QStringLiteral("not json") });
		const auto malformed = ProbeStoredBotHead(values);
		Require(malformed.status == StoredBotHead::Valid
				&& DiscoverBotVersions(malformed.value, {}).status
					== BotDiscoveryStatus::InvalidHead,
			"malformed present bot head accepted");
	}

	// Browse keeps healthy bot slots while upload discovery stays strict.
	{
		auto head = QStringLiteral(R"({"l":"slot2","p":"slot1"})");
		auto meta = QHash<QString, QString>();
		meta.insert(
			BotMetaKey(QStringLiteral("slot2")),
			QStringLiteral("garbage"));
		meta.insert(
			BotMetaKey(QStringLiteral("slot1")),
			SerializeBotMeta(BotMeta{
				.count = 1,
				.time = 1000,
				.device = QStringLiteral("dev1"),
				.hash = QStringLiteral("hash1"),
			}));
		const auto browsed = BrowseBotVersions(head, meta);
		Require(browsed.status == BotDiscoveryStatus::Valid
				&& browsed.versions.size() == 1
				&& browsed.versions[0].slot == QStringLiteral("slot1")
				&& browsed.damagedSlots
					== QStringList({ QStringLiteral("slot2") }),
			"browse lost healthy slot or warning");
		Require(DiscoverBotVersions(head, meta).status
				== BotDiscoveryStatus::InvalidMetadata,
			"upload discovery accepted damaged slot");
	}

	std::cout << "PASS: Nagram NGS folders and Telegram folder RPC boundaries"
		<< std::endl;
}
