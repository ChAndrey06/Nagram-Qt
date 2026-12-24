#pragma once

#include "nagram/core/cloud_storage.h"
#include "nagram/core/options.h"
#include "nagram/ngs/json.h"
#include "nagram/ngs/package.h"
#include "nagram/ngs_sync/operation_tracker.h"
#include "mtproto/sender.h"

#include "base/flat_set.h"
#include "base/weak_ptr.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace Main {
class Session;
} // namespace Main

namespace Nagram::NgsSync {

inline constexpr int kDestinationOff = 0;
inline constexpr int kDestinationBot = 1;
inline constexpr int kDestinationSaved = 2;
inline constexpr int kDestinationChannel = 3;

inline const auto kStateOption = Option<QByteArray>{
	"nagram.ngsSyncState", Scope::Account, QByteArray(),
	Category::Services, "lng_nagram_ngs_sync_title",
	static_cast<unsigned>(Flag::Hidden) };

inline constexpr auto kPasswordMinLength = 8;

void RegisterOptions(Registry &registry);

struct State {
	int destination = kDestinationOff;
	qint64 channelId = 0;
	quint64 channelAccessHash = 0; // persisted for cold-cache resolution
	QByteArray key; // 32 bytes
	QString device; // 12 lowercase hex chars
	qint64 lastVersion = 0;
	QString lastHash;
	qint64 lastUploadTime = 0;
	qint64 lastApplyTime = 0;

	[[nodiscard]] bool configured() const {
		return destination != kDestinationOff && key.size() == 32;
	}
};

struct Version {
	qint64 id = 0;
	qint64 time = 0;
	QString device;
	QString hash;
	QString slot;
	int count = 0;
	qint64 documentId = 0;
	qint64 accessHash = 0;
	qint32 dcId = 0;
	QByteArray fileReference;
};

struct ListResult {
	std::vector<Version> versions;
	QStringList damagedSlots;
};

enum class Error {
	None,
	NotConfigured,
	Busy,
	WrongPassword,
	Network,
	TooLarge,
	InvalidPackage,
	InvalidSettings,
	InvalidFolders,
	BadPassword,
	InvalidBaseline,
	InvalidDestination,
};

[[nodiscard]] QString ErrorText(Error error);

class Service final : public base::has_weak_ptr {
public:
	explicit Service(not_null<Main::Session*> session);
	~Service();

	[[nodiscard]] static Service &For(not_null<Main::Session*> session);
	[[nodiscard]] static Service *Find(not_null<Main::Session*> session);

	[[nodiscard]] State state() const;
	[[nodiscard]] bool busy() const;
	[[nodiscard]] rpl::producer<> changes() const;

	// Password may be empty to keep the current key.
	void configure(
		int destination,
		qint64 channelId,
		const QString &password,
		Fn<void(Error)> done);

	void upload(bool force, Fn<void(Error)> done);
	void list(Fn<void(Error, ListResult)> done);
	void apply(const Version &version, Fn<void(Error)> done);
	void cancel();

private:
	struct OperationState;
	struct ChatDownloadState;
	struct ChatUploadState;
	struct BotUploadState;
	using OperationPtr = std::shared_ptr<OperationState>;
	using ListDone = Fn<void(Error, ListResult)>;
	using DataDone = Fn<void(Error, QByteArray)>;
	using VersionDone = Fn<void(Error, Version)>;
	using ErrorDone = Fn<void(Error)>;

	[[nodiscard]] State loadState() const;
	void saveState(const State &state);
	[[nodiscard]] QString ensureDevice(State &state) const;

	[[nodiscard]] OperationPtr begin();
	[[nodiscard]] bool active(const OperationPtr &op) const;
	bool finishOperation(const OperationPtr &op);
	void finish(const OperationPtr &op, Error error, ErrorDone done);
	void trackRequest(const OperationPtr &op, mtpRequestId id);
	void untrackRequest(const OperationPtr &op, mtpRequestId id);
	[[nodiscard]] bool uploadDestinationValid(const State &state) const;
	[[nodiscard]] bool ensureChannelAccessHash(State &state) const;
	void verifyUploadChannel(
		const OperationPtr &op,
		const State &state,
		Fn<void(Error)> done);
	[[nodiscard]] Error decodeError(Ngs::PackageError error) const;
	Error importSettings(const Ngs::Json &settings);

	void listImpl(
		const OperationPtr &op,
		const State &state,
		ListDone done,
		bool strict);
	void downloadImpl(
		const OperationPtr &op,
		const State &state,
		const Version &version,
		DataDone done);
	void uploadImpl(
		const OperationPtr &op,
		const State &state,
		const QByteArray &data,
		const QString &device,
		qint64 time,
		const QString &shortHash,
		VersionDone done);

	void listChat(const OperationPtr &op, const State &state, ListDone done);
	void downloadChat(
		const OperationPtr &op,
		const State &state,
		const Version &version,
		DataDone done);
	void downloadChatNext(
		const OperationPtr &op,
		const std::shared_ptr<ChatDownloadState> &state,
		qint64 offset);
	void uploadChat(
		const OperationPtr &op,
		const State &state,
		const QByteArray &data,
		const QString &device,
		qint64 time,
		const QString &shortHash,
		VersionDone done);
	void uploadChatPart(
		const OperationPtr &op,
		const std::shared_ptr<ChatUploadState> &state,
		int part);

	void listBot(const OperationPtr &op, ListDone done, bool strict);
	void downloadBot(
		const OperationPtr &op,
		const Version &version,
		DataDone done);
	void uploadBot(
		const OperationPtr &op,
		const QByteArray &data,
		const QString &device,
		qint64 time,
		const QString &shortHash,
		VersionDone done);
	void uploadBotSaveChunk(
		const OperationPtr &op,
		const std::shared_ptr<BotUploadState> &state);
	void uploadBotSaveMeta(
		const OperationPtr &op,
		const std::shared_ptr<BotUploadState> &state);
	void uploadBotReadHead(
		const OperationPtr &op,
		const std::shared_ptr<BotUploadState> &state);
	void uploadBotSaveHead(
		const OperationPtr &op,
		const std::shared_ptr<BotUploadState> &state);
	void uploadBotFinish(
		const OperationPtr &op,
		const std::shared_ptr<BotUploadState> &state);
	void uploadBotCleanup(
		const OperationPtr &op,
		const std::shared_ptr<BotUploadState> &state,
		const QString &obsoleteSlot);

	const not_null<Main::Session*> _session;
	mutable MTP::Sender _api;
	mutable CloudStorage _storage;
	OperationTracker<OperationState> _operations;
	rpl::event_stream<> _changes;

};

} // namespace Nagram::NgsSync
