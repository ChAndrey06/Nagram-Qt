#include "nagram/chats/last_chats.h"

#include "nagram/chats/options.h"
#include "nagram/core/options.h"
#include "nagram/settings/chats.h"

#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_common.h"
#include "dialogs/dialogs_key.h"
#include "history/history.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/painter.h"
#include "ui/style/style_core_scale.h"
#include "ui/unread_badge_paint.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"

#include "styles/style_dialogs.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

#include <QtGui/QContextMenuEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QResizeEvent>
#include <QtGui/QWheelEvent>

#include <algorithm>
#include <map>
#include <memory>

namespace Nagram::LastChats {
namespace {

constexpr auto kTileSize = 58;
constexpr auto kAvatarSize = 44;
constexpr auto kMaximumStored = 500;

[[nodiscard]] std::vector<PeerId> ReadIds(const QString &value) {
	auto result = std::vector<PeerId>();
	if (value.isEmpty()) {
		return result;
	}
	for (const auto &part : value.split(u',', Qt::SkipEmptyParts)) {
		result.push_back(PeerId(part.toULongLong()));
	}
	return result;
}

[[nodiscard]] QString WriteIds(const std::vector<PeerId> &ids) {
	auto parts = QStringList();
	parts.reserve(int(ids.size()));
	for (const auto &id : ids) {
		parts.push_back(QString::number(id.value));
	}
	return parts.join(u',');
}

[[nodiscard]] bool IsLastChatsKey(std::string_view key) {
	return key.starts_with("nagram.lastChats");
}

} // namespace

int TileSize() {
	return style::ConvertScale(kTileSize);
}

namespace {

[[nodiscard]] int AvatarSize() {
	return style::ConvertScale(kAvatarSize);
}

} // namespace

Model::Model(not_null<Main::Session*> session)
: _session(session) {
}

rpl::producer<> Model::changes() const {
	return _changes.events();
}

bool Model::allowed(not_null<History*> history) const {
	const auto peer = history->peer.get();
	auto &options = ForAccount(_session);
	const auto folder = history->folder();
	if (folder && !options.Get(Chats::kLastChatsArchive)) {
		return false;
	}
	if (const auto user = peer->asUser()) {
		return user->isBot()
			? options.Get(Chats::kLastChatsBots)
			: options.Get(Chats::kLastChatsPrivate);
	}
	if (peer->isChat()) {
		return options.Get(Chats::kLastChatsGroups);
	}
	if (const auto channel = peer->asChannel()) {
		if (channel->isMonoforum() || channel->isCommunity()) {
			return options.Get(Chats::kLastChatsAlbums);
		} else if (channel->isForum()) {
			return options.Get(Chats::kLastChatsTopics);
		} else if (channel->isBroadcast()) {
			return options.Get(Chats::kLastChatsChannels);
		}
		return options.Get(Chats::kLastChatsGroups);
	}
	return false;
}

std::vector<Item> Model::items() const {
	auto &options = ForAccount(_session);
	if (!options.Get(Chats::kLastChats)) {
		return {};
	}
	const auto recent = ReadIds(options.Get(Chats::kLastChatsList));
	const auto pinned = ReadIds(options.Get(Chats::kLastChatsPinned));
	auto &owner = _session->data();
	auto result = std::vector<Item>();
	result.reserve(recent.size() + pinned.size());
	const auto add = [&](PeerId id, bool isPinned) {
		if (ranges::any_of(result, [&](const Item &item) {
				return item.id == id;
			})) {
			return;
		}
		const auto history = owner.historyLoaded(id);
		if (!history || !allowed(history)) {
			return;
		}
		result.push_back({ id, isPinned });
	};
	for (const auto &id : pinned) {
		add(id, true);
	}
	for (const auto &id : recent) {
		add(id, false);
	}
	return result;
}

bool Model::pinned(PeerId id) const {
	const auto list = ReadIds(ForAccount(_session).Get(Chats::kLastChatsPinned));
	return ranges::contains(list, id);
}

bool Model::canPin(PeerId id) const {
	const auto list = ReadIds(ForAccount(_session).Get(Chats::kLastChatsPinned));
	return ranges::contains(list, id)
		|| int(list.size()) < Chats::kMaximumLastChats;
}

void Model::record(not_null<PeerData*> peer) {
	if (!peer->isLoaded()) {
		return;
	}
	auto &options = ForAccount(_session);
	auto ids = ReadIds(options.Get(Chats::kLastChatsList));
	if (!ids.empty() && ids.front() == peer->id) {
		return;
	}
	ids.erase(ranges::remove(ids, peer->id), ids.end());
	ids.insert(ids.begin(), peer->id);
	if (int(ids.size()) > kMaximumStored) {
		ids.resize(kMaximumStored);
	}
	Expects(options.Set(Chats::kLastChatsList, WriteIds(ids)));
	_changes.fire({});
}

void Model::remove(PeerId id) {
	auto &options = ForAccount(_session);
	auto recent = ReadIds(options.Get(Chats::kLastChatsList));
	auto pinned = ReadIds(options.Get(Chats::kLastChatsPinned));
	const auto wasRecent = int(recent.size());
	const auto wasPinned = int(pinned.size());
	recent.erase(ranges::remove(recent, id), recent.end());
	pinned.erase(ranges::remove(pinned, id), pinned.end());
	auto changed = false;
	if (int(recent.size()) != wasRecent) {
		Expects(options.Set(Chats::kLastChatsList, WriteIds(recent)));
		changed = true;
	}
	if (int(pinned.size()) != wasPinned) {
		Expects(options.Set(Chats::kLastChatsPinned, WriteIds(pinned)));
		changed = true;
	}
	if (changed) {
		_changes.fire({});
	}
}

void Model::togglePinned(PeerId id) {
	auto &options = ForAccount(_session);
	auto pinned = ReadIds(options.Get(Chats::kLastChatsPinned));
	if (ranges::contains(pinned, id)) {
		pinned.erase(ranges::remove(pinned, id), pinned.end());
	} else {
		if (int(pinned.size()) >= Chats::kMaximumLastChats) {
			return;
		}
		pinned.push_back(id);
	}
	Expects(options.Set(Chats::kLastChatsPinned, WriteIds(pinned)));
	_changes.fire({});
}

void Model::clearKeepPinned() {
	auto &options = ForAccount(_session);
	const auto pinned = ReadIds(options.Get(Chats::kLastChatsPinned));
	auto recent = ReadIds(options.Get(Chats::kLastChatsList));
	const auto was = int(recent.size());
	recent.erase(ranges::remove_if(recent, [&](PeerId id) {
		return !ranges::contains(pinned, id);
	}), recent.end());
	if (int(recent.size()) == was) {
		return;
	}
	Expects(options.Set(Chats::kLastChatsList, WriteIds(recent)));
	_changes.fire({});
}

Model &ModelFor(not_null<Main::Session*> session) {
	struct Entry {
		base::weak_ptr<Main::Session> guard;
		std::unique_ptr<Model> model;
	};
	static auto entries = std::map<Main::Session*, Entry>();
	const auto found = entries.find(session);
	if (found != entries.end() && found->second.guard) {
		return *found->second.model;
	}
	std::erase_if(entries, [](const auto &entry) {
		return !entry.second.guard;
	});
	auto &entry = entries[session];
	entry.guard = base::make_weak(session.get());
	entry.model = std::make_unique<Model>(session);
	return *entry.model;
}

void Watch(not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	controller->activeChatChanges(
	) | rpl::filter([](const Dialogs::Key &key) {
		return key.peer() != nullptr;
	}) | rpl::on_next([session](const Dialogs::Key &key) {
		if (const auto peer = key.peer()) {
			ModelFor(session).record(peer);
		}
	}, controller->lifetime());
}

Strip::Strip(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Ui::RpWidget(parent)
, _controller(controller)
, _session(&controller->session()) {
	setMouseTracking(true);
	setCursor(Qt::PointingHandCursor);

	ModelFor(_session).changes(
	) | rpl::on_next([=] {
		reload();
	}, lifetime());

	ForAccount(_session).changes(
	) | rpl::filter(IsLastChatsKey) | rpl::to_empty | rpl::on_next([=] {
		reload();
	}, lifetime());

	_session->data().chatsListLoadedEvents()
		| rpl::to_empty
		| rpl::on_next([=] {
			reload();
		}, lifetime());

	_session->changes().entryUpdates(
		Data::EntryUpdate::Flag::Repaint
	) | rpl::to_empty | rpl::on_next([=] {
		update();
	}, lifetime());

	_session->changes().historyUpdates(
		Data::HistoryUpdate::Flag::UnreadView
		| Data::HistoryUpdate::Flag::UnreadMentions
		| Data::HistoryUpdate::Flag::UnreadReactions
		| Data::HistoryUpdate::Flag::UnreadPollVotes
		| Data::HistoryUpdate::Flag::Folder
		| Data::HistoryUpdate::Flag::IsPinned
	) | rpl::on_next([=](const Data::HistoryUpdate &change) {
		if (change.flags & (Data::HistoryUpdate::Flag::Folder
				| Data::HistoryUpdate::Flag::IsPinned)) {
			reload();
		} else {
			update();
		}
	}, lifetime());

	_session->changes().peerUpdates(
		Data::PeerUpdate::Flag::Photo
	) | rpl::to_empty | rpl::on_next([=] {
		update();
	}, lifetime());

	reload();
}

Strip::~Strip() = default;

void Strip::reload() {
	auto &model = ModelFor(_session);
	const auto items = model.items();
	auto &owner = _session->data();
	auto entries = std::vector<Entry>();
	entries.reserve(items.size());
	for (const auto &item : items) {
		const auto history = owner.historyLoaded(item.id);
		if (!history) {
			continue;
		}
		entries.push_back({
			.id = item.id,
			.peer = history->peer.get(),
			.history = history,
			.pinned = item.pinned,
		});
	}
	_items = std::move(entries);
	_hovered = -1;
	_pressed = -1;
	setOffset(_offset);
	update();
}

int Strip::indexAt(int x) const {
	if (x < 0 || _items.empty()) {
		return -1;
	}
	const auto local = x + _offset;
	if (local < 0) {
		return -1;
	}
	const auto index = local / TileSize();
	return (index >= 0 && index < int(_items.size())) ? index : -1;
}

void Strip::setOffset(int offset) {
	const auto content = int(_items.size()) * TileSize();
	const auto maxOffset = std::max(0, content - width());
	_offset = std::clamp(offset, 0, maxOffset);
}

void Strip::resizeEvent(QResizeEvent *e) {
	Ui::RpWidget::resizeEvent(e);
	setOffset(_offset);
}

void Strip::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.setClipRect(e->rect());

	const auto tile = TileSize();
	const auto avatar = AvatarSize();
	const auto avatarOffset = (tile - avatar) / 2;
	const auto margin = style::ConvertScale(4);
	const auto counters = ForAccount(_session).Get(Chats::kLastChatsCounters);
	const auto from = std::max(0, _offset / tile);
	const auto to = std::min(
		int(_items.size()),
		(_offset + width() + tile - 1) / tile);

	for (auto i = from; i != to; ++i) {
		const auto &entry = _items[i];
		const auto x = i * tile - _offset;
		const auto rect = QRect(x, 0, tile, tile);
		if (i == _hovered || i == _pressed) {
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(i == _pressed
				? st::dialogsBgActive
				: st::dialogsBgOver);
			const auto inner = rect.adjusted(2, 2, -2, -2);
			const auto radius = inner.width() / 2.;
			p.drawRoundedRect(inner, radius, radius);
		}
		if (!entry.peer) {
			continue;
		}
		auto &view = _userpics[entry.id];
		entry.peer->paintUserpic(
			p,
			view,
			x + avatarOffset,
			avatarOffset,
			avatar);

		if (!counters || !entry.history) {
			continue;
		}
		const auto badges = entry.history->chatListBadgesState();
		if (badges.empty()) {
			continue;
		}
		auto st = Ui::UnreadBadgeStyle();
		st.align = style::al_right;
		st.selected = (i == _hovered || i == _pressed);
		st.muted = badges.unreadMuted
			&& !badges.mention
			&& !badges.reaction;
		const auto right = x + tile - margin;
		const auto bottom = tile - margin;
		if (badges.unreadCounter > 0) {
			const auto count = (badges.unreadCounter > 99)
				? u"99+"_q
				: QString::number(badges.unreadCounter);
			Ui::PaintUnreadBadge(
				p,
				count,
				right,
				bottom - st.size,
				st);
		} else {
			const auto dot = style::ConvertScale(12);
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(st.muted
				? st::dialogsUnreadBgMuted->c
				: st::dialogsUnreadBg->c);
			p.drawEllipse(
				QRect(right - dot, bottom - dot, dot, dot));
		}
	}
}

void Strip::mousePressEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		Ui::RpWidget::mousePressEvent(e);
		return;
	}
	const auto index = indexAt(e->position().toPoint().x());
	if (index >= 0) {
		_pressed = index;
		update();
		e->accept();
	} else {
		Ui::RpWidget::mousePressEvent(e);
	}
}

void Strip::mouseReleaseEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		Ui::RpWidget::mouseReleaseEvent(e);
		return;
	}
	const auto was = _pressed;
	const auto index = indexAt(e->position().toPoint().x());
	_pressed = -1;
	update();
	if (was >= 0 && index == was) {
		activate(index);
		e->accept();
	} else {
		Ui::RpWidget::mouseReleaseEvent(e);
	}
}

void Strip::mouseMoveEvent(QMouseEvent *e) {
	const auto index = indexAt(e->position().toPoint().x());
	if (_hovered != index) {
		_hovered = index;
		update();
	}
}

void Strip::leaveEventHook(QEvent *e) {
	if (_hovered != -1) {
		_hovered = -1;
		update();
	}
	if (_pressed != -1) {
		_pressed = -1;
		update();
	}
	Ui::RpWidget::leaveEventHook(e);
}

void Strip::wheelEvent(QWheelEvent *e) {
	const auto delta = e->angleDelta().x()
		? e->angleDelta().x()
		: e->angleDelta().y();
	setOffset(_offset - delta / 2);
	update();
	e->accept();
}

void Strip::contextMenuEvent(QContextMenuEvent *e) {
	showMenu(indexAt(e->pos().x()), e->globalPos());
	e->accept();
}

void Strip::activate(int index) {
	if (index < 0 || index >= int(_items.size())) {
		return;
	}
	const auto controller = _controller.get();
	if (!controller) {
		return;
	}
	const auto entry = _items[index];
	if (!entry.peer || !entry.history) {
		return;
	}
	ModelFor(&controller->session()).record(entry.peer);
	const auto peer = entry.peer;
	if (const auto channel = peer->asChannel()) {
		if (channel->isCommunity()) {
			if (const auto info = channel->communityInfo()) {
				controller->openCommunity(info);
				return;
			}
		}
	}
	if (peer->isForum() && !peer->isBot()) {
		if (const auto forum = peer->forum()) {
			controller->showForum(
				forum,
				Window::SectionShow(
					Window::SectionShow::Way::ClearStack).withChildColumn());
			if (peer->viewForumAsMessages()) {
				controller->showThread(
					entry.history,
					ShowAtUnreadMsgId,
					Window::SectionShow::Way::ClearStack);
			}
			return;
		}
	}
	controller->showPeerHistory(
		peer,
		Window::SectionShow::Way::ClearStack,
		ShowAtUnreadMsgId);
}

void Strip::showMenu(int index, const QPoint &globalPosition) {
	if (index < 0 || index >= int(_items.size())) {
		return;
	}
	const auto id = _items[index].id;
	const auto weak = _controller;
	const auto isPinned = ModelFor(_session).pinned(id);
	const auto canPin = ModelFor(_session).canPin(id);
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);

	const auto pinAction = _menu->addAction(
		isPinned
			? tr::lng_nagram_last_chats_unpin(tr::now)
			: tr::lng_nagram_last_chats_pin(tr::now),
		[weak, id] {
			if (const auto controller = weak.get()) {
				ModelFor(&controller->session()).togglePinned(id);
			}
		},
		isPinned ? &st::menuIconUnpin : &st::menuIconPin);
	pinAction->setEnabled(canPin);

	_menu->addAction(
		tr::lng_nagram_last_chats_remove(tr::now),
		[weak, id] {
			if (const auto controller = weak.get()) {
				ModelFor(&controller->session()).remove(id);
			}
		},
		&st::menuIconDelete);

	_menu->addAction(
		tr::lng_nagram_last_chats_clear(tr::now),
		[weak] {
			const auto controller = weak.get();
			if (!controller) {
				return;
			}
			controller->show(Ui::MakeConfirmBox({
				.text = tr::lng_nagram_last_chats_clear_sure(),
				.confirmed = [weak](Fn<void()> close) {
					close();
					if (const auto strong = weak.get()) {
						ModelFor(&strong->session()).clearKeepPinned();
					}
				},
			}));
		},
		&st::menuIconClear);

	_menu->addAction(
		tr::lng_nagram_last_chats_settings(tr::now),
		[weak] {
			if (const auto controller = weak.get()) {
				controller->showSettings(Nagram::ChatsId());
			}
		},
		&st::menuIconSettings);

	_menu->addAction(
		tr::lng_nagram_last_chats_disable(tr::now),
		[weak] {
			if (const auto controller = weak.get()) {
				Expects(ForAccount(&controller->session()).Set(
					Chats::kLastChats,
					false));
			}
		},
		&st::menuIconCancel);

	_menu->popup(globalPosition);
}

} // namespace Nagram::LastChats
