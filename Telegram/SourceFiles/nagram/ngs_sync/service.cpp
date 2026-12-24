#include "nagram/ngs_sync/service.h"
#include "nagram/ngs_sync/bot_head_storage.h"

#include "nagram/chats/local_folders.h"
#include "nagram/ngs/settings.h"
#include "nagram/ngs/transport.h"

#include "apiwrap.h"
#include "base/random.h"
#include "base/unixtime.h"
#include "data/data_channel.h"
#include "data/data_chat_filters.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "main/main_session.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRandomGenerator>
#include <QtCore/QDateTime>

#include <algorithm>

namespace Nagram::NgsSync {
namespace {

struct Entry {
	base::weak_ptr<Main::Session> session;
	Service *service = nullptr;
};

[[nodiscard]] std::vector<Entry> &Entries() {
	static auto result = std::vector<Entry>();
	std::erase_if(result, [](const Entry &entry) {
		return !entry.session;
	});
	return result;
}

[[nodiscard]] qint64 NowMs() {
	return QDateTime::currentMSecsSinceEpoch();
}

[[nodiscard]] std::optional<QString> OptionalString(const QString &value) {
	return value.isEmpty()
		? std::nullopt
		: std::make_optional(value);
}

[[nodiscard]] QString HexKey(const QByteArray &key) {
	return QString::fromLatin1(key.toHex());
}

[[nodiscard]] QByteArray UnhexKey(const QString &hex) {
	const auto bytes = QByteArray::fromHex(hex.toLatin1());
	return (bytes.size() == 32) ? bytes : QByteArray();
}

[[nodiscard]] QVector<Ngs::ChatMessage> ParseMessages(
		const MTPmessages_Messages &result) {
	const auto list = result.match([](
			const MTPDmessages_messagesNotModified &) {
		return QVector<MTPMessage>();
	}, [](const auto &data) {
		return data.vmessages().v;
	});
	auto parsed = QVector<Ngs::ChatMessage>();
	parsed.reserve(list.size());
	for (const auto &message : list) {
		message.match([&](const MTPDmessage &data) {
			auto entry = Ngs::ChatMessage();
			entry.id = data.vid().v;
			entry.forwarded = bool(data.vfwd_from());
			entry.text = qs(data.vmessage());
			if (const auto rawMedia = data.vmedia()) {
				(*rawMedia).match([&](const MTPDmessageMediaDocument &media) {
					if (const auto rawDocument = media.vdocument()) {
						(*rawDocument).match([&](const MTPDdocument &document) {
							entry.hasDocument = true;
							entry.documentSize = document.vsize().v;
							entry.documentId = document.vid().v;
							entry.accessHash = document.vaccess_hash().v;
							entry.dcId = document.vdc_id().v;
							entry.fileReference = document.vfile_reference().v;
							for (const auto &attribute : document.vattributes().v) {
								attribute.match([&](
										const MTPDdocumentAttributeFilename &name) {
									if (entry.fileName.isEmpty()) {
										entry.fileName = qs(name.vfile_name());
									}
								}, [](const auto &) {
								});
							}
						}, [](const auto &) {
						});
					}
				}, [](const auto &) {
				});
			}
			parsed.push_back(std::move(entry));
		}, [](const auto &) {
		});
	}
	return parsed;
}

[[nodiscard]] Version ToVersion(const Ngs::ChatVersion &v) {
	return Version{
		.id = v.id,
		.time = v.time,
		.device = v.device,
		.hash = v.hash,
		.slot = {},
		.count = 0,
		.documentId = v.documentId,
		.accessHash = v.accessHash,
		.dcId = v.dcId,
		.fileReference = v.fileReference,
	};
}

[[nodiscard]] Version ToVersion(const Ngs::BotVersion &v) {
	return Version{
		.id = v.id,
		.time = v.time,
		.device = v.device,
		.hash = v.hash,
		.slot = v.slot,
		.count = v.count,
	};
}

[[nodiscard]] QHash<QString, QString> BotMetaMap(
		const CloudStorageValues &values) {
	auto result = QHash<QString, QString>();
	for (auto i = values.cbegin(); i != values.cend(); ++i) {
		if (i->state == CloudStorageValue::State::Missing) {
			continue;
		}
		result.insert(i.key(), i->state == CloudStorageValue::State::String
			? i->value
			: QString());
	}
	return result;
}

[[nodiscard]] bool FreshChannelAllowsUpload(
		const MTPmessages_Chats &result,
		qint64 channelId) {
	auto allowed = false;
	result.match([&](const auto &data) {
		for (const auto &chat : data.vchats().v) {
			chat.match([&](const MTPDchannel &channel) {
				if (channel.vid().v != channelId
					|| channel.is_min()
					|| !channel.is_creator()
					|| !channel.is_broadcast()
					|| channel.is_megagroup()
					|| channel.is_gigagroup()
					|| channel.is_monoforum()) {
					return;
				}
				auto hasActiveUsername = false;
				if (channel.vusernames()) {
					const auto &usernames = *channel.vusernames();
					for (const auto &entry : usernames.v) {
						const auto &data = entry.data();
						if (data.is_active()
							&& !qs(data.vusername()).isEmpty()) {
							hasActiveUsername = true;
							break;
						}
					}
				} else if (!qs(channel.vusername().value_or_empty()).isEmpty()) {
					hasActiveUsername = true;
				}
				if (hasActiveUsername) {
					return;
				}
				allowed = true;
			}, [](const auto &) {
			});
		}
	});
	return allowed;
}

void ApplyDestination(
		not_null<Main::Session*> session,
		State &state,
		int destination,
		qint64 channelId) {
	const auto sameChannel = (state.destination == kDestinationChannel
		&& state.channelId == channelId);
	state.destination = destination;
	state.channelId = channelId;
	if (destination != kDestinationChannel) {
		state.channelAccessHash = 0;
		return;
	}
	if (!sameChannel) {
		state.channelAccessHash = 0;
	}
	if (channelId > 0) {
		if (const auto channel = session->data().channelLoaded(
				ChannelId(channelId));
			channel && channel->accessHash()) {
			state.channelAccessHash = channel->accessHash();
		}
	}
}

[[nodiscard]] std::optional<MTPInputPeer> ChannelPeerFor(
		not_null<Main::Session*> session,
		const State &state) {
	if (const auto channel = session->data().channelLoaded(
			ChannelId(state.channelId))) {
		return channel->input();
	} else if (state.channelAccessHash) {
		return MTP_inputPeerChannel(
			MTP_long(state.channelId),
			MTP_long(qint64(state.channelAccessHash)));
	}
	return std::nullopt;
}

} // namespace

struct Service::OperationState : OperationStateBase {
};

struct Service::ChatDownloadState {
	Version version;
	QByteArray out;
	DataDone done;
};

struct Service::ChatUploadState {
	State state;
	QByteArray data;
	QString device;
	qint64 time = 0;
	QString shortHash;
	QString fileName;
	QString mimeType;
	QString caption;
	qint64 fileId = 0;
	qint64 randomId = 0;
	int parts = 0;
	VersionDone done;
};

struct Service::BotUploadState {
	Ngs::BotUploadPlan plan;
	QString device;
	QString shortHash;
	qint64 time = 0;
	int index = 0;
	VersionDone done;
};

void RegisterOptions(Registry &registry) {
	Expects(registry.Add(kStateOption));
}

QString ErrorText(Error error) {
	switch (error) {
	case Error::None: return QStringLiteral("Done");
	case Error::NotConfigured: return QStringLiteral("Settings sync is not configured.");
	case Error::Busy: return QStringLiteral("Settings sync is busy.");
	case Error::WrongPassword: return QStringLiteral("Wrong password or damaged package.");
	case Error::Network: return QStringLiteral("Network error.");
	case Error::TooLarge: return QStringLiteral("The settings package is too large.");
	case Error::InvalidPackage: return QStringLiteral("Invalid settings package.");
	case Error::InvalidSettings: return QStringLiteral("Invalid settings content.");
	case Error::InvalidFolders: return QStringLiteral("Invalid folders snapshot.");
	case Error::BadPassword: return QStringLiteral("Password must be at least 8 characters.");
	case Error::InvalidBaseline: return QStringLiteral("The saved sync baseline is damaged or incomplete. Upload aborted.");
	case Error::InvalidDestination: return QStringLiteral("The selected sync channel is no longer a private broadcast channel you own.");
	}
	return QStringLiteral("Settings sync error.");
}

Service::Service(not_null<Main::Session*> session)
: _session(session)
, _api(&session->mtp())
, _storage(session) {
}

Service::~Service() {
	cancel();
}

Service &Service::For(not_null<Main::Session*> session) {
	if (const auto found = Find(session)) {
		return *found;
	}
	const auto service = session->lifetime().make_state<Service>(session);
	Entries().push_back({ base::make_weak(session), service });
	return *service;
}

Service *Service::Find(not_null<Main::Session*> session) {
	for (const auto &entry : Entries()) {
		if (entry.session.get() == session) {
			return entry.service;
		}
	}
	return nullptr;
}

State Service::loadState() const {
	auto state = State();
	const auto raw = ForAccount(_session).Get(kStateOption);
	if (raw.isEmpty()) {
		return state;
	}
	const auto parsed = QJsonDocument::fromJson(raw);
	if (!parsed.isObject()) {
		return state;
	}
	const auto object = parsed.object();
	state.destination = object.value(u"destination"_q).toInt(0);
	state.channelId = object.value(u"channelId"_q).toString().toLongLong();
	state.channelAccessHash = object.value(
		u"channelAccessHash"_q).toString().toULongLong();
	state.key = UnhexKey(object.value(u"key"_q).toString());
	state.device = object.value(u"device"_q).toString();
	state.lastVersion = object.value(u"lastVersion"_q).toString().toLongLong();
	state.lastHash = object.value(u"lastHash"_q).toString();
	state.lastUploadTime = object.value(u"lastUploadTime"_q).toString().toLongLong();
	state.lastApplyTime = object.value(u"lastApplyTime"_q).toString().toLongLong();
	return state;
}

void Service::saveState(const State &state) {
	auto object = QJsonObject();
	object.insert(u"destination"_q, state.destination);
	object.insert(u"channelId"_q, QString::number(state.channelId));
	object.insert(
		u"channelAccessHash"_q,
		QString::number(qulonglong(state.channelAccessHash)));
	object.insert(u"key"_q, HexKey(state.key));
	object.insert(u"device"_q, state.device);
	object.insert(u"lastVersion"_q, QString::number(state.lastVersion));
	object.insert(u"lastHash"_q, state.lastHash);
	object.insert(u"lastUploadTime"_q, QString::number(state.lastUploadTime));
	object.insert(u"lastApplyTime"_q, QString::number(state.lastApplyTime));
	ForAccount(_session).Set(
		kStateOption,
		QJsonDocument(object).toJson(QJsonDocument::Compact));
	_changes.fire({});
}

QString Service::ensureDevice(State &state) const {
	if (state.device.size() == 12) {
		return state.device;
	}
	auto bytes = QByteArray(6, Qt::Uninitialized);
	for (auto i = 0; i != 6; ++i) {
		bytes[i] = char(QRandomGenerator::global()->generate() & 0xFF);
	}
	state.device = QString::fromLatin1(bytes.toHex());
	return state.device;
}

State Service::state() const {
	return loadState();
}

bool Service::busy() const {
	return _operations.busy();
}

rpl::producer<> Service::changes() const {
	return _changes.events();
}

auto Service::begin() -> OperationPtr {
	return _operations.begin();
}

bool Service::active(const OperationPtr &op) const {
	return _operations.active(op);
}

bool Service::finishOperation(const OperationPtr &op) {
	return _operations.finish(op);
}

void Service::finish(const OperationPtr &op, Error error, ErrorDone done) {
	if (!finishOperation(op)) {
		return;
	}
	if (done) {
		done(error);
	}
}

void Service::trackRequest(const OperationPtr &op, mtpRequestId id) {
	_operations.trackRequest(op, id);
}

void Service::untrackRequest(const OperationPtr &op, mtpRequestId id) {
	_operations.untrackRequest(op, id);
}

bool Service::uploadDestinationValid(const State &state) const {
	if (state.destination == kDestinationSaved) {
		return true;
	} else if (state.destination != kDestinationChannel) {
		return state.destination == kDestinationBot;
	} else if (state.channelId <= 0) {
		return false;
	}
	const auto channel = _session->data().channelLoaded(
		ChannelId(state.channelId));
	return channel
		&& channel->amCreator()
		&& channel->isBroadcast()
		&& !channel->hasUsername()
		&& !channel->isPublic()
		&& !channel->isMegagroup();
}

bool Service::ensureChannelAccessHash(State &state) const {
	if (state.destination != kDestinationChannel || state.channelId <= 0) {
		if (state.destination != kDestinationChannel) {
			state.channelAccessHash = 0;
		}
		return false;
	}
	if (const auto channel = _session->data().channelLoaded(
			ChannelId(state.channelId));
		channel && channel->accessHash()) {
		state.channelAccessHash = channel->accessHash();
		return true;
	}
	return state.channelAccessHash != 0;
}

void Service::verifyUploadChannel(
		const OperationPtr &op,
		const State &state,
		Fn<void(Error)> done) {
	if (!active(op)) {
		return;
	} else if (state.destination != kDestinationChannel) {
		done(Error::None);
		return;
	} else if (state.channelId <= 0) {
		done(Error::InvalidDestination);
		return;
	}
	const auto channel = _session->data().channelLoaded(
		ChannelId(state.channelId));
	if (channel) {
		if (!uploadDestinationValid(state)) {
			done(Error::InvalidDestination);
			return;
		}
	} else if (!state.channelAccessHash) {
		done(Error::InvalidDestination);
		return;
	}
	const auto input = channel
		? channel->inputChannel()
		: MTP_inputChannel(
			MTP_long(state.channelId),
			MTP_long(qint64(state.channelAccessHash)));
	const auto requestId = _api.request(MTPchannels_GetChannels(
		MTP_vector<MTPInputChannel>(1, input)
	)).done([=](const MTPmessages_Chats &result, mtpRequestId id) {
		untrackRequest(op, id);
		if (!active(op)) {
			return;
		} else if (!FreshChannelAllowsUpload(result, state.channelId)) {
			done(Error::InvalidDestination);
			return;
		}
		result.match([&](const auto &data) {
			_session->data().processChats(data.vchats());
		});
		auto updated = loadState();
		if (updated.destination == state.destination
			&& updated.channelId == state.channelId) {
			if (const auto loaded = _session->data().channelLoaded(
					ChannelId(state.channelId));
				loaded && loaded->accessHash()) {
				updated.channelAccessHash = loaded->accessHash();
				saveState(updated);
			}
		}
		done(Error::None);
	}).fail([=](const MTP::Error &, mtpRequestId id) {
		untrackRequest(op, id);
		if (!active(op)) {
			return;
		}
		done(Error::Network);
	}).send();
	trackRequest(op, requestId);
}

void Service::cancel() {
	for (const auto id : _operations.cancelWithRequests()) {
		_api.request(mtpRequestId(id)).cancel();
	}
	_storage.cancel();
}

void Service::configure(
		int destination,
		qint64 channelId,
		const QString &password,
		Fn<void(Error)> done) {
	if (_operations.busy()) {
		done(Error::Busy);
		return;
	}
	if (destination == kDestinationOff) {
		if (password.isEmpty()) {
			auto state = loadState();
			ApplyDestination(_session, state, kDestinationOff, 0);
			saveState(state);
			done(Error::None);
			return;
		} else if (password.size() < kPasswordMinLength) {
			done(Error::BadPassword);
			return;
		}
		const auto op = begin();
		const auto weak = base::make_weak(this);
		const auto userId = qint64(_session->userId().bare);
		crl::async([=]() mutable {
			const auto key = Ngs::DeriveKey(password, userId);
			crl::on_main(weak, [this, op, key, destination, channelId, done] {
				if (!active(op)) {
					return;
				}
				if (key.size() != 32) {
					finish(op, Error::InvalidPackage, done);
					return;
				}
				auto state = loadState();
				state.key = key;
				state.lastVersion = 0;
				state.lastHash.clear();
				ApplyDestination(
					_session,
					state,
					destination,
					channelId);
				saveState(state);
				finish(op, Error::None, done);
			});
		});
		return;
	}
	if (destination != kDestinationBot
		&& destination != kDestinationSaved
		&& destination != kDestinationChannel) {
		done(Error::NotConfigured);
		return;
	}
	if (destination == kDestinationChannel && channelId <= 0) {
		done(Error::NotConfigured);
		return;
	}
	if (!password.isEmpty()) {
		if (password.size() < kPasswordMinLength) {
			done(Error::BadPassword);
			return;
		}
		const auto op = begin();
		const auto weak = base::make_weak(this);
		const auto userId = qint64(_session->userId().bare);
		crl::async([=]() mutable {
			const auto key = Ngs::DeriveKey(password, userId);
			crl::on_main(weak, [this, op, key, destination, channelId, done] {
				if (!active(op)) {
					return;
				}
				if (key.size() != 32) {
					finish(op, Error::InvalidPackage, done);
					return;
				}
				auto state = loadState();
				state.key = key;
				state.lastVersion = 0;
				state.lastHash.clear();
				ApplyDestination(
					_session,
					state,
					destination,
					channelId);
				ensureDevice(state);
				saveState(state);
				finish(op, Error::None, done);
			});
		});
		return;
	}
	auto state = loadState();
	if (state.key.size() != 32) {
		done(Error::NotConfigured);
		return;
	}
	if (state.destination != destination || state.channelId != channelId) {
		state.lastVersion = 0;
		state.lastHash.clear();
	}
	ApplyDestination(_session, state, destination, channelId);
	ensureDevice(state);
	saveState(state);
	done(Error::None);
}

Error Service::decodeError(Ngs::PackageError error) const {
	switch (error) {
	case Ngs::PackageError::None: return Error::None;
	case Ngs::PackageError::NotAPackage:
	case Ngs::PackageError::DecryptFailed:
	case Ngs::PackageError::InvalidKey:
		return Error::WrongPassword;
	case Ngs::PackageError::JsonInvalid:
		return Error::InvalidPackage;
	case Ngs::PackageError::PlainTooLarge:
	case Ngs::PackageError::DeflateFailed:
	case Ngs::PackageError::InflateFailed:
		return Error::InvalidPackage;
	default:
		return Error::InvalidPackage;
	}
}

Error Service::importSettings(const Ngs::Json &settings) {
	if (const auto *folders = settings.Find(Ngs::SettingsFoldersKey())) {
		if (folders->IsNull()) {
			Chats::ClearSnapshot(_session);
		} else if (folders->IsString()) {
			if (!Chats::SetRawSnapshot(
					_session,
					folders->AsString().toUtf8())) {
				return Error::InvalidFolders;
			}
		}
	}
	if (const auto *nkmr = settings.Find(QStringLiteral("nkmrcfg"))) {
		if (nkmr->IsObject()) {
			const auto applyBool = [&](const QString &key, bool &target) {
				if (const auto *value = nkmr->Find(key)) {
					if (value->IsBool()) {
						target = value->AsBool();
					} else if (value->IsString()) {
						const auto text = value->AsString();
						if (text == u"true"_q) {
							target = true;
						} else if (text == u"false"_q) {
							target = false;
						}
					}
				}
			};
			auto createFolders = ForDevice().Get(Chats::kNagramFolders);
			const auto wasCreate = createFolders;
			applyBool(QStringLiteral("NagramFolders"), createFolders);
			if (createFolders != wasCreate) {
				ForDevice().Set(Chats::kNagramFolders, createFolders);
			}
			auto onlyLocal = ForDevice().Get(Chats::kShowOnlyNagramFolders);
			const auto wasOnly = onlyLocal;
			applyBool(QStringLiteral("ShowOnlyNagramFolders"), onlyLocal);
			if (onlyLocal != wasOnly) {
				ForDevice().Set(Chats::kShowOnlyNagramFolders, onlyLocal);
			}
		}
	}
	_session->data().chatsFilters().refreshLocalFolders();
	return Error::None;
}

void Service::upload(bool force, Fn<void(Error)> done) {
	if (_operations.busy()) {
		done(Error::Busy);
		return;
	}
	auto state = loadState();
	if (!state.configured()) {
		done(Error::NotConfigured);
		return;
	}
	if (state.destination == kDestinationChannel) {
		const auto oldHash = state.channelAccessHash;
		const auto resolved = ensureChannelAccessHash(state);
		if (oldHash != state.channelAccessHash) {
			saveState(state);
		}
		if (!resolved || state.channelId <= 0) {
			done(Error::InvalidDestination);
			return;
		}
	} else if (!uploadDestinationValid(state)) {
		done(Error::InvalidDestination);
		return;
	}
	ensureDevice(state);
	const auto device = state.device;
	saveState(state);
	const auto weak = base::make_weak(this);
	const auto op = begin();
	const auto startListing = [=] {
	listImpl(op, state, [=](Error error, ListResult listed) {
		if (!active(op)) {
			return;
		} else if (error != Error::None) {
			finish(op, error, done);
			return;
		}
		auto versions = std::move(listed.versions);
		const auto proceed = [=](std::optional<Ngs::Json> baseline) {
			if (!active(op)) {
				return;
			} else if (!uploadDestinationValid(state)) {
				finish(op, Error::InvalidDestination, done);
				return;
			}
			auto changes = Ngs::DesktopChanges();
			changes.nkmrcfg.push_back({
				QStringLiteral("NagramFolders"),
				Ngs::Json::MakeBool(
					ForDevice().Get(Chats::kNagramFolders)),
			});
			changes.nkmrcfg.push_back({
				QStringLiteral("ShowOnlyNagramFolders"),
				Ngs::Json::MakeBool(
					ForDevice().Get(Chats::kShowOnlyNagramFolders)),
			});
			const auto raw = Chats::RawSnapshot(_session);
			if (!raw.isEmpty()) {
				if (!Ngs::FolderSnapshot::Parse(raw)) {
					finish(op, Error::InvalidFolders, done);
					return;
				}
				changes.folders = Ngs::DesktopChanges::FolderAction::SetSnapshot;
				changes.folderSnapshot = QString::fromUtf8(raw);
			}
			const auto key = state.key;
			const auto time = NowMs();
			crl::async([=,
					baseline = std::move(baseline),
					changes = std::move(changes)]() mutable {
				struct Prepared {
					Error error = Error::None;
					QByteArray package;
					QString hash;
					QString shortHash;
				};
				auto prepared = Prepared();
				const auto merged = Ngs::MergeForUpload(baseline, changes);
				if (!merged.Ok()) {
					prepared.error = (merged.error == Ngs::SettingsError::BadFolders)
						? Error::InvalidFolders
						: Error::InvalidSettings;
				} else {
					const auto hash = Ngs::ContentHash(merged.settings);
					if (force || hash != state.lastHash) {
						const auto encoded = Ngs::EncodeSettingsPackage(
							key,
							merged.settings);
						if (!encoded.Ok()) {
							prepared.error = Error::InvalidPackage;
						} else {
							prepared.package = encoded.package;
							prepared.hash = hash;
							prepared.shortHash = Ngs::ShortHash(hash);
						}
					} else {
						prepared.hash.clear();
					}
				}
				crl::on_main(weak, [this,
						op,
						prepared = std::move(prepared),
						device,
						time,
						done]() mutable {
					if (!active(op)) {
						return;
					} else if (prepared.error != Error::None) {
						finish(op, prepared.error, done);
						return;
					} else if (prepared.hash.isEmpty()) {
						finish(op, Error::None, done);
						return;
					}
					const auto state = loadState();
					if (!uploadDestinationValid(state)) {
						finish(op, Error::InvalidDestination, done);
						return;
					}
					const auto hash = prepared.hash;
					uploadImpl(
						op,
						state,
						prepared.package,
						device,
						time,
						prepared.shortHash,
						[=](Error uploadError, Version version) {
							if (!active(op)) {
								return;
							}
							if (uploadError == Error::None) {
								auto updated = loadState();
								updated.lastVersion = std::max(
									updated.lastVersion,
									version.id);
								updated.lastHash = hash;
								updated.lastUploadTime = time;
								saveState(updated);
							}
							finish(op, uploadError, done);
						});
				});
			});
		};
		if (versions.empty()) {
			proceed(std::nullopt);
			return;
		}
		downloadImpl(
			op,
			state,
			versions.front(),
			[=](Error downloadError, QByteArray data) {
				if (!active(op)) {
					return;
				} else if (downloadError != Error::None) {
					finish(op, downloadError, done);
					return;
				}
				const auto key = state.key;
				crl::async([=, data = std::move(data)]() mutable {
					auto decoded = Ngs::DecodeSettingsPackage(key, data);
					const auto valid = decoded.Ok()
						&& Ngs::ValidateSettings(decoded.document).Ok();
					crl::on_main(weak, [this,
							op,
							decoded = std::move(decoded),
							valid,
							done,
							proceed]() mutable {
						if (!active(op)) {
							return;
						} else if (!decoded.Ok()) {
							finish(op, decodeError(decoded.error), done);
							return;
						} else if (!valid) {
							finish(op, Error::InvalidSettings, done);
							return;
						}
						proceed(std::move(decoded.document));
					});
				});
			});
	}, true);
	};
	if (state.destination == kDestinationChannel) {
		verifyUploadChannel(op, state, [=](Error error) {
			if (!active(op)) {
				return;
			} else if (error != Error::None) {
				finish(op, error, done);
				return;
			}
			startListing();
		});
	} else {
		startListing();
	}
}

void Service::list(Fn<void(Error, ListResult)> done) {
	if (_operations.busy()) {
		done(Error::Busy, {});
		return;
	}
	auto state = loadState();
	if (!state.configured()) {
		done(Error::NotConfigured, {});
		return;
	}
	if (state.destination == kDestinationChannel) {
		const auto oldHash = state.channelAccessHash;
		const auto resolved = ensureChannelAccessHash(state);
		if (oldHash != state.channelAccessHash) {
			saveState(state);
		}
		if (!resolved || state.channelId <= 0) {
			done(Error::InvalidDestination, {});
			return;
		}
	}
	const auto op = begin();
	listImpl(op, state, [=](Error error, ListResult result) {
		if (!finishOperation(op)) {
			return;
		}
		done(error, std::move(result));
	}, false);
}

void Service::apply(const Version &version, Fn<void(Error)> done) {
	if (_operations.busy()) {
		done(Error::Busy);
		return;
	}
	const auto state = loadState();
	if (!state.configured()) {
		done(Error::NotConfigured);
		return;
	}
	const auto weak = base::make_weak(this);
	const auto op = begin();
	downloadImpl(op, state, version, [=](Error error, QByteArray data) {
		if (!active(op)) {
			return;
		} else if (error != Error::None) {
			finish(op, error, done);
			return;
		}
		const auto key = state.key;
		crl::async([=, data = std::move(data)]() mutable {
			auto decoded = Ngs::DecodeSettingsPackage(key, data);
			const auto valid = decoded.Ok()
				&& Ngs::ValidateSettings(decoded.document).Ok();
			crl::on_main(weak, [this,
					op,
					decoded = std::move(decoded),
					valid,
					version,
					done]() mutable {
				if (!active(op)) {
					return;
				}
				if (!decoded.Ok()) {
					finish(op, decodeError(decoded.error), done);
					return;
				} else if (!valid) {
					finish(op, Error::InvalidSettings, done);
					return;
				}
				const auto imported = importSettings(decoded.document);
				if (imported != Error::None) {
					finish(op, imported, done);
					return;
				}
				auto updated = loadState();
				updated.lastVersion = std::max(updated.lastVersion, version.id);
				updated.lastHash = Ngs::ContentHash(decoded.document);
				updated.lastApplyTime = NowMs();
				saveState(updated);
				finish(op, Error::None, done);
			});
		});
	});
}

void Service::listImpl(
		const OperationPtr &op,
		const State &state,
		ListDone done,
		bool strict) {
	if (state.destination == kDestinationBot) {
		listBot(op, std::move(done), strict);
	} else {
		listChat(op, state, std::move(done));
	}
}

void Service::downloadImpl(
		const OperationPtr &op,
		const State &state,
		const Version &version,
		DataDone done) {
	if (state.destination == kDestinationBot) {
		downloadBot(op, version, std::move(done));
	} else {
		downloadChat(op, state, version, std::move(done));
	}
}

void Service::uploadImpl(
		const OperationPtr &op,
		const State &state,
		const QByteArray &data,
		const QString &device,
		qint64 time,
		const QString &shortHash,
		VersionDone done) {
	if (state.destination == kDestinationBot) {
		uploadBot(op, data, device, time, shortHash, std::move(done));
	} else {
		uploadChat(op, state, data, device, time, shortHash, std::move(done));
	}
}

// ---------------------------------------------------------------------------
// Chat transport: Saved Messages / private channel (NGS1 chat sync format)
// ---------------------------------------------------------------------------

void Service::listChat(
		const OperationPtr &op,
		const State &state,
		ListDone done) {
	if (!active(op)) {
		return;
	}
	auto peer = MTPInputPeer();
	if (state.destination == kDestinationSaved) {
		peer = _session->user()->input();
	} else {
		const auto resolved = ChannelPeerFor(_session, state);
		if (!resolved) {
			done(Error::InvalidDestination, {});
			return;
		}
		peer = *resolved;
	}
	struct ListState {
		int pending = 2;
		bool searchFailed = false;
		bool historyFailed = false;
		QVector<Ngs::ChatMessage> search;
		QVector<Ngs::ChatMessage> history;
		ListDone done;
	};
	const auto shared = std::make_shared<ListState>();
	shared->done = std::move(done);
	const auto finishOne = [this, op, shared] {
		if (--shared->pending > 0) {
			return;
		} else if (!active(op)) {
			return;
		}
		auto done = std::move(shared->done);
		if (shared->searchFailed || shared->historyFailed) {
			done(Error::Network, {});
			return;
		}
		const auto versions = Ngs::CollectChatVersions(
			shared->search,
			shared->history);
		auto result = ListResult();
		result.versions.reserve(versions.size());
		for (const auto &version : versions) {
			result.versions.push_back(ToVersion(version));
		}
		done(Error::None, std::move(result));
	};
	const auto searchId = _api.request(MTPmessages_Search(
		MTP_flags(0),
		peer,
		MTP_string(Ngs::ChatSyncTag()),
		MTP_inputPeerEmpty(),
		MTP_inputPeerEmpty(),
		MTPVector<MTPReaction>(),
		MTP_int(0),
		MTP_inputMessagesFilterDocument(),
		MTP_int(0),
		MTP_int(0),
		MTP_int(0),
		MTP_int(0),
		MTP_int(30),
		MTP_int(0),
		MTP_int(0),
		MTP_long(0)
	)).done([=](const MTPmessages_Messages &result, mtpRequestId id) {
		untrackRequest(op, id);
		if (!active(op)) {
			return;
		}
		shared->search = ParseMessages(result);
		finishOne();
	}).fail([=](const MTP::Error &, mtpRequestId id) {
		untrackRequest(op, id);
		if (!active(op)) {
			return;
		}
		shared->searchFailed = true;
		finishOne();
	}).send();
	trackRequest(op, searchId);
	const auto historyId = _api.request(MTPmessages_GetHistory(
		peer,
		MTP_int(0),
		MTP_int(0),
		MTP_int(0),
		MTP_int(40),
		MTP_int(0),
		MTP_int(0),
		MTP_long(0)
	)).done([=](const MTPmessages_Messages &result, mtpRequestId id) {
		untrackRequest(op, id);
		if (!active(op)) {
			return;
		}
		shared->history = ParseMessages(result);
		finishOne();
	}).fail([=](const MTP::Error &, mtpRequestId id) {
		untrackRequest(op, id);
		if (!active(op)) {
			return;
		}
		shared->historyFailed = true;
		finishOne();
	}).send();
	trackRequest(op, historyId);
}

void Service::downloadChat(
		const OperationPtr &op,
		const State &,
		const Version &version,
		DataDone done) {
	if (!active(op)) {
		return;
	}
	auto state = std::make_shared<ChatDownloadState>();
	state->version = version;
	state->done = std::move(done);
	downloadChatNext(op, state, 0);
}

void Service::downloadChatNext(
		const OperationPtr &op,
		const std::shared_ptr<ChatDownloadState> &state,
		qint64 offset) {
	if (!active(op)) {
		return;
	}
	const auto &version = state->version;
	const auto location = MTP_inputDocumentFileLocation(
		MTP_long(version.documentId),
		MTP_long(version.accessHash),
		MTP_bytes(version.fileReference),
		MTP_string(QString()));
	const auto requestId = _api.request(MTPupload_GetFile(
		MTP_flags(MTPupload_GetFile::Flag::f_precise),
		location,
		MTP_long(offset),
		MTP_int(int(Ngs::kChatDownloadChunkSize))
	)).done([this, op, state](const MTPupload_File &result, mtpRequestId id) {
		untrackRequest(op, id);
		if (!active(op)) {
			return;
		}
		if (result.type() != mtpc_upload_file) {
			state->done(Error::Network, {});
			return;
		}
		const auto bytes = result.c_upload_file().vbytes().v;
		state->out.append(bytes);
		const auto step = Ngs::ChatAfterDownloadChunk(
			state->out.size(),
			bytes.size());
		if (step.failed) {
			state->done(Error::TooLarge, {});
		} else if (!step.finished) {
			downloadChatNext(op, state, step.nextOffset);
		} else {
			state->done(Error::None, state->out);
		}
	}).fail([this, op, state](const MTP::Error &, mtpRequestId id) {
		untrackRequest(op, id);
		if (!active(op)) {
			return;
		}
		state->done(Error::Network, {});
	}).toDC(MTP::ShiftDcId(version.dcId, 0)).send();
	trackRequest(op, requestId);
}

void Service::uploadChat(
		const OperationPtr &op,
		const State &state,
		const QByteArray &data,
		const QString &device,
		qint64 time,
		const QString &shortHash,
		VersionDone done) {
	if (!active(op)) {
		return;
	}
	if (state.destination == kDestinationChannel
		&& !uploadDestinationValid(state)) {
		done(Error::InvalidDestination, {});
		return;
	}
	const auto plan = Ngs::MakeChatUploadPlan(
		data.size(),
		device,
		time,
		shortHash);
	if (!plan) {
		done(Error::TooLarge, {});
		return;
	}
	auto upload = std::make_shared<ChatUploadState>();
	upload->state = state;
	upload->data = data;
	upload->device = device;
	upload->time = time;
	upload->shortHash = shortHash;
	upload->fileName = plan->fileName;
	upload->mimeType = plan->mimeType;
	upload->caption = plan->caption;
	upload->parts = plan->parts;
	upload->fileId = qint64(base::RandomValue<quint64>());
	upload->randomId = qint64(base::RandomValue<quint64>());
	upload->done = std::move(done);
	uploadChatPart(op, upload, 0);
}

void Service::uploadChatPart(
		const OperationPtr &op,
		const std::shared_ptr<ChatUploadState> &state,
		int part) {
	if (!active(op)) {
		return;
	} else if (part >= state->parts) {
		const auto sendFinal = [this, op, state] {
			if (!active(op)) {
				return;
			}
			auto peer = MTPInputPeer();
			if (state->state.destination == kDestinationSaved) {
				peer = _session->user()->input();
			} else {
				const auto resolved = ChannelPeerFor(_session, state->state);
				if (!resolved) {
					state->done(Error::InvalidDestination, {});
					return;
				}
				peer = *resolved;
			}
			const auto requestId = _api.request(MTPmessages_SendMedia(
				MTP_flags(MTPmessages_SendMedia::Flag::f_silent),
				peer,
				MTPInputReplyTo(),
				MTP_inputMediaUploadedDocument(
					MTP_flags(MTPDinputMediaUploadedDocument::Flag::f_force_file),
					MTP_inputFile(
						MTP_long(state->fileId),
						MTP_int(state->parts),
						MTP_string(state->fileName),
						MTP_string(QString())),
					MTPInputFile(),
					MTP_string(state->mimeType),
					MTP_vector<MTPDocumentAttribute>(
						1,
						MTP_documentAttributeFilename(
							MTP_string(state->fileName))),
					MTPVector<MTPInputDocument>(),
					MTPInputPhoto(),
					MTPint(),
					MTPint()),
				MTP_string(state->caption),
				MTP_long(state->randomId),
				MTPReplyMarkup(),
				MTPVector<MTPMessageEntity>(),
				MTPint(),
				MTPint(),
				MTPInputPeer(),
				MTPInputQuickReplyShortcut(),
				MTPlong(),
				MTPlong(),
				MTPSuggestedPost()
			)).done([this, op, state](const MTPUpdates &result, mtpRequestId id) {
				untrackRequest(op, id);
				if (!active(op)) {
					return;
				}
				auto messageId = qint64(0);
				const auto check = [&](const MTPUpdate &update) {
					update.match([&](const MTPDupdateMessageID &data) {
						if (data.vrandom_id().v == state->randomId) {
							messageId = data.vid().v;
						}
					}, [](const auto &) {
					});
				};
				result.match([&](const MTPDupdates &data) {
					ranges::for_each(data.vupdates().v, check);
				}, [&](const MTPDupdatesCombined &data) {
					ranges::for_each(data.vupdates().v, check);
				}, [&](const MTPDupdateShort &data) {
					check(data.vupdate());
				}, [&](const MTPDupdateShortSentMessage &data) {
					messageId = data.vid().v;
				}, [](const auto &) {
				});
				_session->api().applyUpdates(result);
				if (!messageId) {
					state->done(Error::Network, {});
					return;
				}
				state->done(Error::None, Version{
					.id = messageId,
					.time = state->time,
					.device = state->device,
					.hash = state->shortHash,
				});
			}).fail([this, op, state](const MTP::Error &, mtpRequestId id) {
				untrackRequest(op, id);
				if (!active(op)) {
					return;
				}
				state->done(Error::Network, {});
			}).send();
			trackRequest(op, requestId);
		};
		if (state->state.destination == kDestinationChannel) {
			verifyUploadChannel(
				op,
				state->state,
				[=](Error error) {
					if (!active(op)) {
						return;
					} else if (error != Error::None) {
						state->done(error, {});
						return;
					}
					sendFinal();
				});
		} else {
			sendFinal();
		}
		return;
	}

	const auto offset = qint64(part) * Ngs::kChatUploadPartSize;
	const auto chunk = state->data.mid(offset, Ngs::kChatUploadPartSize);
	const auto requestId = _api.request(MTPupload_SaveFilePart(
		MTP_long(state->fileId),
		MTP_int(part),
		MTP_bytes(chunk)
	)).done([this, op, state, part](const MTPBool &, mtpRequestId id) {
		untrackRequest(op, id);
		if (!active(op)) {
			return;
		}
		uploadChatPart(op, state, part + 1);
	}).fail([this, op, state](const MTP::Error &, mtpRequestId id) {
		untrackRequest(op, id);
		if (!active(op)) {
			return;
		}
		state->done(Error::Network, {});
	}).send();
	trackRequest(op, requestId);
}

// ---------------------------------------------------------------------------
// Bot transport: @NextAloneBot storage via CloudStorage
// ---------------------------------------------------------------------------

void Service::listBot(
		const OperationPtr &op,
		ListDone done,
		bool strict) {
	if (!active(op)) {
		return;
	}
	_storage.values(
		{ Ngs::BotHeadKey() },
		[=](const CloudStorageValues &headMap) {
			if (!active(op)) {
				return;
			}
			const auto storedHead = ProbeStoredBotHead(headMap);
			if (storedHead.status == Ngs::StoredBotHead::Missing) {
				done(Error::None, {});
				return;
			} else if (storedHead.status != Ngs::StoredBotHead::Valid) {
				done(Error::InvalidBaseline, {});
				return;
			}
			const auto headValue = std::optional<QString>(storedHead.value);
			const auto probe = strict
				? Ngs::DiscoverBotVersions(headValue, {})
				: Ngs::BrowseBotVersions(headValue, {});
			if (probe.status == Ngs::BotDiscoveryStatus::VerifiedAbsent) {
				done(Error::None, {});
				return;
			} else if (probe.status == Ngs::BotDiscoveryStatus::InvalidHead) {
				done(Error::InvalidBaseline, {});
				return;
			}
			const auto head = Ngs::ParseBotHead(headValue);
			const auto slotList = Ngs::BotHeadSlots(head);
			_storage.values(
				Ngs::BotMetaKeysForSlots(slotList),
				[=](const CloudStorageValues &metaMap) {
					if (!active(op)) {
						return;
					}
					const auto meta = BotMetaMap(metaMap);
					const auto discovery = strict
						? Ngs::DiscoverBotVersions(headValue, meta)
						: Ngs::BrowseBotVersions(headValue, meta);
					if (discovery.status == Ngs::BotDiscoveryStatus::InvalidHead
						|| discovery.status
							== Ngs::BotDiscoveryStatus::InvalidMetadata) {
						done(Error::InvalidBaseline, {});
						return;
					}
					auto result = ListResult();
					result.versions.reserve(discovery.versions.size());
					for (const auto &version : discovery.versions) {
						result.versions.push_back(ToVersion(version));
					}
					if (!strict) {
						result.damagedSlots = discovery.damagedSlots;
					}
					done(Error::None, std::move(result));
				},
				[=] {
					if (!active(op)) {
						return;
					}
					done(Error::Network, {});
				});
		},
		[=] {
			if (!active(op)) {
				return;
			}
			done(Error::Network, {});
		});
}

void Service::downloadBot(
		const OperationPtr &op,
		const Version &version,
		DataDone done) {
	if (!active(op)) {
		return;
	}
	const auto keys = Ngs::BotChunkKeys(version.slot, version.count);
	_storage.values(
		keys,
		[=](const CloudStorageValues &values) {
			if (!active(op)) {
				return;
			}
			auto chunks = QStringList();
			chunks.reserve(keys.size());
			for (const auto &key : keys) {
				const auto found = values.constFind(key);
				if (found == values.constEnd()
					|| found->state == CloudStorageValue::State::Missing) {
					done(Error::Network, {});
					return;
				} else if (found->state != CloudStorageValue::State::String
					|| found->value.isEmpty()) {
					done(Error::InvalidPackage, {});
					return;
				}
				chunks.push_back(found->value);
			}
			const auto decoded = Ngs::DecodeBotChunks(chunks);
			if (!decoded) {
				done(Error::InvalidPackage, {});
				return;
			}
			done(Error::None, *decoded);
		},
		[=] {
			if (!active(op)) {
				return;
			}
			done(Error::Network, {});
		});
}

void Service::uploadBot(
		const OperationPtr &op,
		const QByteArray &data,
		const QString &device,
		qint64 time,
		const QString &shortHash,
		VersionDone done) {
	if (!active(op)) {
		return;
	}
	const auto plan = Ngs::MakeBotUploadPlan(
		data,
		device,
		time,
		shortHash);
	if (!plan) {
		done(Error::TooLarge, {});
		return;
	}
	auto state = std::make_shared<BotUploadState>();
	state->plan = *plan;
	state->device = device;
	state->shortHash = shortHash;
	state->time = time;
	state->done = std::move(done);
	uploadBotSaveChunk(op, state);
}

void Service::uploadBotSaveChunk(
		const OperationPtr &op,
		const std::shared_ptr<BotUploadState> &state) {
	if (!active(op)) {
		return;
	}
	if (state->index < int(state->plan.chunks.size())) {
		const auto index = state->index++;
		_storage.save(
			state->plan.chunkKeys[index],
			state->plan.chunks[index],
			[this, op, state] {
				if (!active(op)) {
					return;
				}
				uploadBotSaveChunk(op, state);
			},
			[this, op, state] {
				if (!active(op)) {
					return;
				}
				state->done(Error::Network, {});
			});
		return;
	}
	uploadBotSaveMeta(op, state);
}

void Service::uploadBotSaveMeta(
		const OperationPtr &op,
		const std::shared_ptr<BotUploadState> &state) {
	if (!active(op)) {
		return;
	}
	_storage.save(
		state->plan.metaKey,
		state->plan.metaValue,
		[this, op, state] {
			if (!active(op)) {
				return;
			}
			_storage.values(
				{ Ngs::BotHeadKey() },
				[this, op, state](const CloudStorageValues &headMap) {
					if (!active(op)) {
						return;
					}
					const auto storedHead = ProbeStoredBotHead(headMap);
					if (storedHead.status == Ngs::StoredBotHead::Empty
						|| storedHead.status == Ngs::StoredBotHead::Invalid) {
						state->done(Error::InvalidBaseline, {});
						return;
					}
					const auto headValue
						= (storedHead.status == Ngs::StoredBotHead::Valid)
						? std::optional<QString>(storedHead.value)
						: std::optional<QString>();
					const auto probe = Ngs::DiscoverBotVersions(
						headValue,
						{});
					if (probe.status == Ngs::BotDiscoveryStatus::InvalidHead) {
						state->done(Error::InvalidBaseline, {});
						return;
					}
					const auto switched = Ngs::SwitchBotHead(
						headValue,
						state->plan.slot);
					_storage.save(
						Ngs::BotHeadKey(),
						switched.newHeadValue,
						[this, op, state, obsolete = switched.obsoleteSlot] {
							if (!active(op)) {
								return;
							}
							if (!obsolete) {
								uploadBotFinish(op, state);
								return;
							}
							uploadBotCleanup(op, state, *obsolete);
						},
						[this, op, state] {
							if (!active(op)) {
								return;
							}
							state->done(Error::Network, {});
						});
				},
				[this, op, state] {
					if (!active(op)) {
						return;
					}
					state->done(Error::Network, {});
				});
		},
		[this, op, state] {
			if (!active(op)) {
				return;
			}
			state->done(Error::Network, {});
		});
}

void Service::uploadBotCleanup(
		const OperationPtr &op,
		const std::shared_ptr<BotUploadState> &state,
		const QString &obsoleteSlot) {
	if (!active(op)) {
		return;
	}
	_storage.values(
		{ Ngs::BotMetaKey(obsoleteSlot) },
		[this, op, state, obsoleteSlot](
				const CloudStorageValues &metaMap) {
			if (!active(op)) {
				return;
			}
			const auto metaIt = metaMap.constFind(
				Ngs::BotMetaKey(obsoleteSlot));
			const auto metaValue = (metaIt != metaMap.constEnd()
					&& metaIt->state == CloudStorageValue::State::String)
				? OptionalString(metaIt->value)
				: std::optional<QString>();
			const auto keys = Ngs::BotDeleteSlotKeys(
				obsoleteSlot,
				0,
				metaValue);
			_storage.remove(
				keys,
				[this, op, state] {
					if (!active(op)) {
						return;
					}
					uploadBotFinish(op, state);
				},
				[this, op, state] {
					if (!active(op)) {
						return;
					}
					uploadBotFinish(op, state);
				});
		},
		[this, op, state] {
			if (!active(op)) {
				return;
			}
			uploadBotFinish(op, state);
		});
}

void Service::uploadBotFinish(
		const OperationPtr &op,
		const std::shared_ptr<BotUploadState> &state) {
	if (!active(op)) {
		return;
	}
	state->done(Error::None, Version{
		.id = state->time,
		.time = state->time,
		.device = state->device,
		.hash = state->shortHash,
		.slot = state->plan.slot,
		.count = int(state->plan.chunks.size()),
	});
}

} // namespace Nagram::NgsSync
