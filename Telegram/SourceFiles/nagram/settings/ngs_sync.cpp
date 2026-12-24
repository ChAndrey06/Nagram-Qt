#include "nagram/settings/ngs_sync.h"

#include "nagram/chats/local_folders.h"
#include "nagram/ngs_sync/service.h"

#include "apiwrap.h"
#include "base/unixtime.h"
#include "data/data_channel.h"
#include "data/data_session.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/widgets/labels.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_settings.h"

namespace Nagram {
namespace {

using namespace NgsSync;

[[nodiscard]] QString ErrorTextTr(Error error) {
	switch (error) {
	case Error::None: return QString();
	case Error::NotConfigured:
		return tr::lng_nagram_ngs_sync_not_configured(tr::now);
	case Error::Busy: return tr::lng_nagram_ngs_sync_busy(tr::now);
	case Error::WrongPassword:
		return tr::lng_nagram_ngs_sync_wrong_password(tr::now);
	case Error::Network: return tr::lng_nagram_ngs_sync_network(tr::now);
	case Error::TooLarge: return tr::lng_nagram_ngs_sync_too_large(tr::now);
	case Error::InvalidPackage:
		return tr::lng_nagram_ngs_sync_invalid_package(tr::now);
	case Error::InvalidSettings:
		return tr::lng_nagram_ngs_sync_invalid_settings(tr::now);
	case Error::InvalidFolders:
		return tr::lng_nagram_ngs_sync_invalid_folders(tr::now);
	case Error::BadPassword:
		return tr::lng_nagram_ngs_sync_bad_password(tr::now);
	case Error::InvalidBaseline:
		return tr::lng_nagram_ngs_sync_invalid_baseline(tr::now);
	case Error::InvalidDestination:
		return tr::lng_nagram_ngs_sync_invalid_destination(tr::now);
	}
	return ErrorText(error);
}

[[nodiscard]] rpl::producer<State> StateValue(Main::Session *session) {
	auto *service = &Service::For(session);
	return rpl::single(rpl::empty)
		| rpl::then(service->changes())
		| rpl::map([=] { return service->state(); });
}

[[nodiscard]] QString VersionLine(const Version &version) {
	const auto date = langDateTime(
		base::unixtime::parse(version.time / 1000));
	return date
		+ QStringLiteral(" \u00B7 ")
		+ version.device
		+ QStringLiteral(" \u00B7 ")
		+ version.hash.left(16);
}

struct Progress {
	bool finished = false;
	base::weak_qptr<Ui::GenericBox> box;
};

[[nodiscard]] std::shared_ptr<Progress> ShowProgress(
		not_null<Window::SessionController*> controller,
		rpl::producer<QString> title,
		const QString &text,
		Fn<void()> cancel) {
	const auto progress = std::make_shared<Progress>();
	auto box = Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(std::move(title));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			text,
			st::boxLabel));
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		box->lifetime().add([=] {
			if (!progress->finished && cancel) {
				cancel();
			}
		});
	});
	progress->box = box.data();
	controller->show(std::move(box));
	return progress;
}

void FinishProgress(
		not_null<Window::SessionController*> controller,
		const std::shared_ptr<Progress> &progress,
		const QString &toast) {
	progress->finished = true;
	if (const auto box = progress->box.get()) {
		box->closeBox();
	}
	if (!toast.isEmpty()) {
		controller->showToast(toast);
	}
}

void AskPassword(
		not_null<Window::SessionController*> controller,
		Fn<void(QString)> done) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::lng_nagram_ngs_sync_password());
		const auto keyRow = box->addRow(object_ptr<Ui::RpWidget>(box));
		keyRow->resize(keyRow->width(), st::defaultInputField.heightMin);
		const auto field = Ui::CreateChild<Ui::PasswordInput>(
			keyRow,
			st::defaultInputField,
			tr::lng_nagram_ngs_sync_password_placeholder());
		keyRow->widthValue(
		) | rpl::on_next([=](int width) {
			field->resize(width, field->height());
		}, keyRow->lifetime());
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_nagram_ngs_sync_password_about(),
			st::boxDividerLabel));
		box->setFocusCallback([=] { field->setFocus(); });
		const auto submit = [=] {
			const auto text = field->getLastText();
			if (text.size() < kPasswordMinLength) {
				box->showToast(tr::lng_nagram_ngs_sync_password_short(tr::now));
				return;
			}
			done(text);
			crl::on_main(box, [=] { box->closeBox(); });
		};
		QObject::connect(field, &QLineEdit::returnPressed, box, submit);
		box->addButton(tr::lng_settings_save(), submit);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

void ConfigureDestination(
		not_null<Window::SessionController*> controller,
		int destination,
		qint64 channelId) {
	auto &service = Service::For(&controller->session());
	const auto finish = crl::guard(controller, [=](Error error) {
		if (error == Error::None) {
			controller->showToast(
				tr::lng_nagram_ngs_sync_saved_toast(tr::now));
		} else {
			controller->showToast(ErrorTextTr(error));
		}
	});
	auto *servicePtr = &service;
	if (service.state().key.size() == 32) {
		service.configure(destination, channelId, QString(), finish);
	} else {
		AskPassword(controller, crl::guard(controller, [=](QString password) {
			servicePtr->configure(destination, channelId, password, finish);
		}));
	}
}

void ChooseChannelBox(
		not_null<Window::SessionController*> controller,
		Fn<void(qint64)> chosen) {
	const auto session = &controller->session();
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::lng_nagram_ngs_sync_choose_channel());
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_nagram_ngs_sync_choose_channel_about(),
			st::boxDividerLabel));
		auto channels = std::vector<not_null<ChannelData*>>();
		session->data().enumerateBroadcasts([&](
				not_null<ChannelData*> channel) {
			if (channel->amCreator()
				&& channel->isBroadcast()
				&& !channel->hasUsername()) {
				channels.push_back(channel);
			}
		});
		if (channels.empty()) {
			box->addRow(object_ptr<Ui::FlatLabel>(
				box,
				tr::lng_nagram_ngs_sync_no_channels(),
				st::boxLabel));
		}
		for (const auto channel : channels) {
			const auto id = qint64(peerToChannel(channel->id).bare);
			const auto button = box->addRow(object_ptr<Ui::SettingsButton>(
				box,
				rpl::single(channel->name()),
				st::settingsButtonNoIcon));
			button->setClickedCallback(crl::guard(controller, [=] {
				chosen(id);
				crl::on_main(box, [=] { box->closeBox(); });
			}));
		}
		box->addButton(
			tr::lng_nagram_ngs_sync_create_channel(),
			crl::guard(controller, [=] {
				using Flag = MTPchannels_CreateChannel::Flag;
				session->api().request(MTPchannels_CreateChannel(
					MTP_flags(Flag::f_broadcast),
					MTP_string(QStringLiteral("Nagram Sync")),
					MTP_string(QStringLiteral(
						"Settings sync packages for Nagram")),
					MTPInputGeoPoint(),
					MTPstring(),
					MTP_int(0)
				)).done(crl::guard(box, [=](
						const MTPUpdates &result) {
					session->api().applyUpdates(result);
					auto created = qint64(0);
					const auto scan = [&](const QVector<MTPChat> &chats) {
						for (const auto &chat : chats) {
							if (chat.type() == mtpc_channel) {
								created = chat.c_channel().vid().v;
								break;
							}
						}
					};
					switch (result.type()) {
					case mtpc_updates:
						scan(result.c_updates().vchats().v);
						break;
					case mtpc_updatesCombined:
						scan(result.c_updatesCombined().vchats().v);
						break;
					default:
						break;
					}
					if (created > 0) {
						controller->showToast(
							tr::lng_nagram_ngs_sync_channel_created(tr::now));
						chosen(created);
						crl::on_main(box, [=] { box->closeBox(); });
					} else {
						box->showToast(
							tr::lng_nagram_ngs_sync_network(tr::now));
					}
				})).fail(crl::guard(box, [=](const MTP::Error &) {
					box->showToast(tr::lng_nagram_ngs_sync_network(tr::now));
				})).send();
			}));
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

void ShowVersionsBox(
		not_null<Window::SessionController*> controller,
		ListResult result);

void ApplyVersion(
		not_null<Window::SessionController*> controller,
		const Version &version) {
	auto &service = Service::For(&controller->session());
	if (service.busy()) {
		controller->showToast(tr::lng_nagram_ngs_sync_busy(tr::now));
		return;
	}
	const auto progress = ShowProgress(
		controller,
		tr::lng_nagram_ngs_sync_versions_title(),
		tr::lng_nagram_ngs_sync_downloading(tr::now),
		[service = &service] { service->cancel(); });
	service.apply(version, crl::guard(controller, [=](Error error) {
		if (error == Error::None) {
			if (Chats::OnlyLocalFolders()) {
				const auto active = controller->activeChatsFilterCurrent();
				if (active && !Chats::IsLocalFolder(active)) {
					controller->setActiveChatsFilter(0);
				}
			}
			FinishProgress(
				controller,
				progress,
				tr::lng_nagram_ngs_sync_applied(tr::now));
		} else {
			FinishProgress(controller, progress, ErrorTextTr(error));
		}
	}));
}

void ShowVersionsBox(
		not_null<Window::SessionController*> controller,
		ListResult result) {
	const auto shared = std::make_shared<ListResult>(std::move(result));
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::lng_nagram_ngs_sync_versions_title());
		if (!shared->damagedSlots.empty()) {
			box->addRow(object_ptr<Ui::FlatLabel>(
				box,
				tr::lng_nagram_ngs_sync_versions_damaged(
					tr::now,
					lt_slots,
					shared->damagedSlots.join(QStringLiteral(", "))),
				st::boxDividerLabel));
		}
		if (shared->versions.empty()) {
			box->addRow(object_ptr<Ui::FlatLabel>(
				box,
				tr::lng_nagram_ngs_sync_versions_empty(),
				st::boxLabel));
		}
		for (const auto &version : shared->versions) {
			const auto button = box->addRow(object_ptr<Ui::SettingsButton>(
				box,
				rpl::single(VersionLine(version)),
				st::settingsButtonNoIcon));
			button->setClickedCallback(crl::guard(controller, [=] {
				ApplyVersion(controller, version);
				crl::on_main(box, [=] { box->closeBox(); });
			}));
		}
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	}));
}

} // namespace

rpl::producer<QString> NgsSyncDestinationLabel(
		not_null<Main::Session*> session) {
	const auto raw = session.get();
	return StateValue(raw) | rpl::map([=](State state) {
		switch (state.destination) {
		case kDestinationBot:
			return tr::lng_nagram_ngs_sync_bot(tr::now);
		case kDestinationSaved:
			return tr::lng_nagram_ngs_sync_saved(tr::now);
		case kDestinationChannel: {
			auto text = tr::lng_nagram_ngs_sync_channel(tr::now);
			if (state.channelId > 0) {
				text += QStringLiteral(": ")
					+ raw->data().channel(
						ChannelId(state.channelId))->name();
			}
			return text;
		}
		default:
			return tr::lng_nagram_ngs_sync_off(tr::now);
		}
	}) | rpl::distinct_until_changed();
}

rpl::producer<QString> NgsSyncPasswordLabel(
		not_null<Main::Session*> session) {
	return StateValue(session) | rpl::map([](State state) {
		return (state.key.size() == 32)
			? tr::lng_nagram_ngs_sync_password_set(tr::now)
			: tr::lng_nagram_ngs_sync_password_unset(tr::now);
	}) | rpl::distinct_until_changed();
}

rpl::producer<QString> NgsSyncStatusLabel(
		not_null<Main::Session*> session) {
	return StateValue(session) | rpl::map([](State state) {
		const auto at = std::max(state.lastApplyTime, state.lastUploadTime);
		return at
			? tr::lng_nagram_ngs_sync_last(
				tr::now,
				lt_date,
				langDateTime(base::unixtime::parse(at / 1000)))
			: tr::lng_nagram_ngs_sync_never(tr::now);
	}) | rpl::distinct_until_changed();
}

void ChooseNgsSyncDestination(
		not_null<Window::SessionController*> controller) {
	const auto current = Service::For(&controller->session()).state();
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::lng_nagram_ngs_sync_destination());
		const auto group = std::make_shared<Ui::RadioenumGroup<int>>(
			current.destination);
		const auto add = [&](int value, QString text) {
			box->addRow(object_ptr<Ui::Radioenum<int>>(
				box,
				group,
				value,
				std::move(text),
				st::settingsSendType),
				st::settingsSendTypePadding);
		};
		add(kDestinationOff, tr::lng_nagram_ngs_sync_off(tr::now));
		add(kDestinationBot, tr::lng_nagram_ngs_sync_bot(tr::now));
		add(kDestinationSaved, tr::lng_nagram_ngs_sync_saved(tr::now));
		add(kDestinationChannel, tr::lng_nagram_ngs_sync_channel(tr::now));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_nagram_ngs_sync_about(),
			st::boxDividerLabel));
		group->setChangedCallback(crl::guard(controller, [=](int value) {
			if (value == kDestinationOff) {
				ConfigureDestination(controller, kDestinationOff, 0);
			} else if (value == kDestinationChannel) {
				ChooseChannelBox(controller, crl::guard(controller, [=](
						qint64 channelId) {
					ConfigureDestination(
						controller,
						kDestinationChannel,
						channelId);
				}));
			} else {
				ConfigureDestination(controller, value, 0);
			}
			crl::on_main(box, [=] { box->closeBox(); });
		}));
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	}));
}

void SetNgsSyncPassword(
		not_null<Window::SessionController*> controller) {
	AskPassword(controller, crl::guard(controller, [=](QString password) {
		auto *service = &Service::For(&controller->session());
		const auto state = service->state();
		service->configure(
			state.destination,
			state.channelId,
			password,
			crl::guard(controller, [=](Error error) {
				controller->showToast((error == Error::None)
					? tr::lng_nagram_ngs_sync_password_saved(tr::now)
					: ErrorTextTr(error));
			}));
	}));
}

void NgsSyncUpload(not_null<Window::SessionController*> controller) {
	auto &service = Service::For(&controller->session());
	if (service.busy()) {
		controller->showToast(tr::lng_nagram_ngs_sync_busy(tr::now));
		return;
	}
	const auto progress = ShowProgress(
		controller,
		tr::lng_nagram_ngs_sync_title(),
		tr::lng_nagram_ngs_sync_uploading(tr::now),
		[service = &service] { service->cancel(); });
	service.upload(true, crl::guard(controller, [=](Error error) {
		FinishProgress(
			controller,
			progress,
			(error == Error::None)
				? tr::lng_nagram_ngs_sync_uploaded(tr::now)
				: ErrorTextTr(error));
	}));
}

void NgsSyncVersions(not_null<Window::SessionController*> controller) {
	auto &service = Service::For(&controller->session());
	if (service.busy()) {
		controller->showToast(tr::lng_nagram_ngs_sync_busy(tr::now));
		return;
	}
	const auto progress = ShowProgress(
		controller,
		tr::lng_nagram_ngs_sync_versions_title(),
		tr::lng_nagram_ngs_sync_listing(tr::now),
		[service = &service] { service->cancel(); });
	service.list(crl::guard(controller, [=](
			Error error,
			ListResult result) {
		FinishProgress(controller, progress, QString());
		if (error != Error::None) {
			controller->showToast(ErrorTextTr(error));
			return;
		}
		ShowVersionsBox(controller, std::move(result));
	}));
}

} // namespace Nagram
