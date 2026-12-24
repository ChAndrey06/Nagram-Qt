#pragma once

#include "base/unique_qptr.h"
#include "base/weak_ptr.h"
#include "data/data_types.h"
#include "nagram/chats/options.h"
#include "ui/rp_widget.h"
#include "ui/userpic_view.h"

#include "base/flat_map.h"
#include "rpl/rpl.h"

#include <vector>

class PeerData;
class History;
class QContextMenuEvent;
class QEvent;
class QMouseEvent;
class QPainter;
class QResizeEvent;
class QWheelEvent;

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Nagram::LastChats {

struct Item {
	PeerId id;
	bool pinned = false;
};

class Model final {
public:
	explicit Model(not_null<Main::Session*> session);

	[[nodiscard]] rpl::producer<> changes() const;
	[[nodiscard]] std::vector<Item> items() const;
	[[nodiscard]] bool pinned(PeerId id) const;
	[[nodiscard]] bool canPin(PeerId id) const;

	void record(not_null<PeerData*> peer);
	void remove(PeerId id);
	void togglePinned(PeerId id);
	void clearKeepPinned();

private:
	[[nodiscard]] bool allowed(not_null<History*> history) const;

	Main::Session *_session = nullptr;
	rpl::event_stream<> _changes;
};

[[nodiscard]] Model &ModelFor(not_null<Main::Session*> session);
void Watch(not_null<Window::SessionController*> controller);
[[nodiscard]] int TileSize();

class Strip final : public Ui::RpWidget {
public:
	Strip(
		QWidget *parent,
		not_null<Window::SessionController*> controller);
	~Strip();

	void reload();

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;
	void contextMenuEvent(QContextMenuEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;

private:
	struct Entry {
		PeerId id;
		PeerData *peer = nullptr;
		History *history = nullptr;
		bool pinned = false;
	};

	[[nodiscard]] int indexAt(int x) const;
	void setOffset(int offset);
	void activate(int index);
	void showMenu(int index, const QPoint &globalPosition);

	std::vector<Entry> _items;
	base::flat_map<PeerId, Ui::PeerUserpicView> _userpics;
	base::weak_ptr<Window::SessionController> _controller;
	Main::Session *_session = nullptr;
	base::unique_qptr<Ui::PopupMenu> _menu;
	int _offset = 0;
	int _hovered = -1;
	int _pressed = -1;
};

} // namespace Nagram::LastChats
