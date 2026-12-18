#pragma once

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace Zanjeer {

void Start();
void StartSession(not_null<Main::Session*> session);

void ResolveChatLink(
	not_null<Main::Session*> session,
	const QString &link,
	Fn<void(PeerData*)> done);

[[nodiscard]] rpl::producer<bool> UsesAppValue(not_null<UserData*> user);

[[nodiscard]] rpl::producer<TextWithEntities> DeveloperText();
void OpenDeveloperChat(not_null<Window::SessionController*> controller);

} // namespace Zanjeer
