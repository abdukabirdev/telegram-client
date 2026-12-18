#pragma once

namespace Main {
class Session;
} // namespace Main

namespace Data {
class ChatFilter;
} // namespace Data

namespace Ui {
class VerticalLayout;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Zanjeer {

struct ServerFolder {
	QString name;
	QString type;
	QStringList chats;

	friend inline bool operator==(
		const ServerFolder &,
		const ServerFolder &) = default;
};

[[nodiscard]] bool IsLocalFilter(FilterId id);
[[nodiscard]] int LocalFiltersCount(not_null<Main::Session*> session);

[[nodiscard]] std::vector<Data::ChatFilter> TakeLocalFilters(
	std::vector<Data::ChatFilter> &list);
void InsertLocalFilters(
	not_null<Main::Session*> session,
	std::vector<Data::ChatFilter> &list,
	std::vector<Data::ChatFilter> &&local);

void StartFolders(
	not_null<Main::Session*> session,
	rpl::producer<std::vector<ServerFolder>> folders);
void ResolvePendingChats(not_null<Main::Session*> session);

[[nodiscard]] FilterId AllocateLocalFilterId(
	not_null<Main::Session*> session);
void SetupShareLocalFolder(
	not_null<Ui::VerticalLayout*> container,
	not_null<Window::SessionController*> window,
	Fn<std::optional<Data::ChatFilter>()> collect);

[[nodiscard]] QString ConvertFolderLink(const QString &url);
void ShowImportFolderBox(
	not_null<Window::SessionController*> window,
	const QString &query);

} // namespace Zanjeer
