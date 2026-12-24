#include "nagram/settings/last_chats.h"

#include "nagram/chats/options.h"
#include "nagram/core/options.h"

#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/settings_builder.h"
#include "ui/widgets/buttons.h"
#include "ui/wrap/slide_wrap.h"

#include "styles/style_settings.h"

namespace Nagram {
namespace {

using namespace ::Settings::Builder;

void AddAccountToggle(
		SectionBuilder &builder,
		const Option<bool> &option,
		rpl::producer<QString> title,
		QString id,
		QStringList keywords) {
	const auto session = builder.session();
	auto &options = ForAccount(session);
	const auto button = builder.addButton({
		.id = std::move(id),
		.title = std::move(title),
		.st = &st::settingsButtonNoIcon,
		.toggled = options.Value(option),
		.keywords = std::move(keywords),
	});
	if (button) {
		button->toggledChanges(
		) | rpl::on_next([&options, option](bool value) {
			Expects(options.Set(option, value));
		}, button->lifetime());
	}
}

} // namespace

void AddLastChatsSettings(SectionBuilder &builder) {
	AddAccountToggle(
		builder,
		Chats::kLastChats,
		tr::lng_nagram_last_chats_option(),
		u"nagram/chats/last-chats-enabled"_q,
		{ u"recent"_q, u"last"_q, u"panel"_q, u"strip"_q, u"chats"_q });
	builder.addDividerText(tr::lng_nagram_last_chats_note());

	auto &options = ForAccount(builder.session());
	builder.scope([&] {
		AddAccountToggle(
			builder,
			Chats::kLastChatsCounters,
			tr::lng_nagram_last_chats_counters(),
			u"nagram/chats/last-chats-counters"_q,
			{ u"counter"_q, u"unread"_q, u"reaction"_q });
		AddAccountToggle(
			builder,
			Chats::kLastChatsArchive,
			tr::lng_nagram_last_chats_archive(),
			u"nagram/chats/last-chats-archive"_q,
			{ u"archive"_q, u"archived"_q });
		builder.addSubsectionTitle({
			.id = u"nagram/chats/last-chats-types"_q,
			.title = tr::lng_nagram_last_chats_types(),
			.keywords = {
				u"types"_q,
				u"private"_q,
				u"groups"_q,
				u"channels"_q,
				u"bots"_q,
				u"topics"_q,
				u"albums"_q,
			},
		});
		AddAccountToggle(
			builder,
			Chats::kLastChatsPrivate,
			tr::lng_nagram_last_chats_private(),
			u"nagram/chats/last-chats-private"_q,
			{ u"private"_q, u"user"_q });
		AddAccountToggle(
			builder,
			Chats::kLastChatsGroups,
			tr::lng_nagram_last_chats_groups(),
			u"nagram/chats/last-chats-groups"_q,
			{ u"group"_q, u"groups"_q });
		AddAccountToggle(
			builder,
			Chats::kLastChatsChannels,
			tr::lng_nagram_last_chats_channels(),
			u"nagram/chats/last-chats-channels"_q,
			{ u"channel"_q, u"channels"_q });
		AddAccountToggle(
			builder,
			Chats::kLastChatsBots,
			tr::lng_nagram_last_chats_bots(),
			u"nagram/chats/last-chats-bots"_q,
			{ u"bot"_q, u"bots"_q });
		AddAccountToggle(
			builder,
			Chats::kLastChatsTopics,
			tr::lng_nagram_last_chats_topics(),
			u"nagram/chats/last-chats-topics"_q,
			{ u"topic"_q, u"topics"_q, u"forum"_q });
		AddAccountToggle(
			builder,
			Chats::kLastChatsAlbums,
			tr::lng_nagram_last_chats_albums(),
			u"nagram/chats/last-chats-albums"_q,
			{ u"album"_q, u"albums"_q });
	}, options.Value(Chats::kLastChats));
}

} // namespace Nagram
