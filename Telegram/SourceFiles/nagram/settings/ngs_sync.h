#pragma once

#include <QtCore/QString>

#include <rpl/rpl.h>

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace Nagram {

[[nodiscard]] rpl::producer<QString> NgsSyncDestinationLabel(
	not_null<Main::Session*> session);
[[nodiscard]] rpl::producer<QString> NgsSyncPasswordLabel(
	not_null<Main::Session*> session);
[[nodiscard]] rpl::producer<QString> NgsSyncStatusLabel(
	not_null<Main::Session*> session);
void ChooseNgsSyncDestination(
	not_null<Window::SessionController*> controller);
void SetNgsSyncPassword(
	not_null<Window::SessionController*> controller);
void NgsSyncUpload(not_null<Window::SessionController*> controller);
void NgsSyncVersions(not_null<Window::SessionController*> controller);

} // namespace Nagram
