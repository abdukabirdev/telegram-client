#include "ayu/features/zanjeer/zanjeer_folders.h"

#include "ayu/features/zanjeer/zanjeer_server.h"
#include "base/qthelp_url.h"
#include "base/timer.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_chat_filters.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "storage/storage_account.h"
#include "ui/boxes/confirm_box.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/vertical_list.h"
#include "window/window_session_controller.h"

#include "styles/style_settings.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

namespace Zanjeer {
namespace {

constexpr auto kFirstLocalId = FilterId(1000000);
constexpr auto kFiltersPref = "zanjeer_folders";
constexpr auto kServerPref = "zanjeer_folders_server";
constexpr auto kVersion = qint32(1);
constexpr auto kMaxCount = quint32(1000);
constexpr auto kMaxSharedChats = 200;
constexpr auto kMaxSharedTitle = 64;
constexpr auto kMaxSharedLink = 4000; // a message holds 4096 characters
constexpr auto kResolveDelay = crl::time(3000);
constexpr auto kFolderLink = "https://postixai.uz/zanjeergram/folder?data=";

using Flag = Data::ChatFilter::Flag;
using Flags = Data::ChatFilter::Flags;

base::flat_set<QString> Resolving;

struct StoredPeer {
	quint64 id = 0;
	quint64 accessHash = 0;
};

struct StoredFilter {
	FilterId id = 0;
	int index = 0;
	QString title;
	QByteArray titleTags;
	quint32 flags = 0;
	QString emoji;
	qint32 colorIndex = -1;
	std::vector<StoredPeer> always;
	std::vector<StoredPeer> pinned;
	std::vector<StoredPeer> never;
};

struct ServerFolderState {
	QString name;
	FilterId id = 0;
	QStringList seen;
	QStringList pending;
};

struct ServerState {
	FilterId nextId = kFirstLocalId;
	std::vector<ServerFolderState> folders;
};

[[nodiscard]] bool AmIn(not_null<PeerData*> peer) {
	if (const auto channel = peer->asChannel()) {
		return channel->amIn();
	} else if (const auto chat = peer->asChat()) {
		return chat->amIn();
	}
	return true;
}

[[nodiscard]] bool HasFolderNamed(
		not_null<Main::Session*> session,
		const QString &name) {
	return ranges::any_of(
		session->data().chatsFilters().list(),
		[&](const Data::ChatFilter &filter) {
			return !filter.titleText().text.trimmed().compare(
				name,
				Qt::CaseInsensitive);
		});
}

[[nodiscard]] Flags TypeFlags(const QString &types) {
	auto result = Flags();
	for (const auto &type : types.split(u',', Qt::SkipEmptyParts)) {
		const auto name = type.trimmed();
		if (name == u"channels"_q) {
			result |= Flag::Channels;
		} else if (name == u"groups"_q) {
			result |= Flag::Groups;
		} else if (name == u"private"_q) {
			result |= Flag::Contacts | Flag::NonContacts;
		} else if (name == u"bots"_q) {
			result |= Flag::Bots;
		}
	}
	return result;
}

[[nodiscard]] QString TypeNames(Flags flags) {
	auto result = QStringList();
	if (flags & Flag::Channels) {
		result.push_back(u"channels"_q);
	}
	if (flags & Flag::Groups) {
		result.push_back(u"groups"_q);
	}
	if ((flags & Flag::Contacts) && (flags & Flag::NonContacts)) {
		result.push_back(u"private"_q);
	}
	if (flags & Flag::Bots) {
		result.push_back(u"bots"_q);
	}
	return result.join(u',');
}

[[nodiscard]] QByteArray SerializeFilters(
		const std::vector<Data::ChatFilter> &list) {
	auto result = QByteArray();
	auto stream = QDataStream(&result, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_1);
	const auto writePeers = [&](const auto &histories) {
		auto peers = std::vector<StoredPeer>();
		for (const auto &history : histories) {
			const auto peer = history->peer;
			if (peer->isLoaded() && !AmIn(peer)) {
				continue;
			}
			const auto user = peer->asUser();
			const auto channel = peer->asChannel();
			peers.push_back({
				.id = peer->id.value,
				.accessHash = (user
					? user->accessHash()
					: channel
					? channel->accessHash()
					: 0),
			});
		}
		stream << quint32(peers.size());
		for (const auto &peer : peers) {
			stream << peer.id << peer.accessHash;
		}
	};
	const auto count = ranges::count_if(
		list,
		IsLocalFilter,
		&Data::ChatFilter::id);
	stream << kVersion << quint32(count);
	for (auto i = 0; i != int(list.size()); ++i) {
		const auto &filter = list[i];
		if (!IsLocalFilter(filter.id())) {
			continue;
		}
		const auto &title = filter.titleText();
		const auto color = filter.colorIndex();
		stream
			<< qint32(filter.id())
			<< qint32(i)
			<< title.text
			<< TextUtilities::SerializeTags(
				TextUtilities::ConvertEntitiesToTextTags(title.entities))
			<< quint32(filter.flags().value())
			<< filter.iconEmoji()
			<< qint32(color ? int(*color) : -1);
		writePeers(filter.always());
		writePeers(filter.pinned());
		writePeers(filter.never());
	}
	return result;
}

[[nodiscard]] std::vector<StoredFilter> ReadFilters(
		not_null<Main::Session*> session) {
	const auto bytes = session->local().readPref<QByteArray>(kFiltersPref);
	if (bytes.isEmpty()) {
		return {};
	}
	auto stream = QDataStream(bytes);
	stream.setVersion(QDataStream::Qt_5_1);
	auto version = qint32();
	auto count = quint32();
	stream >> version >> count;
	if (stream.status() != QDataStream::Ok
		|| version != kVersion
		|| count > kMaxCount) {
		return {};
	}
	const auto readPeers = [&](std::vector<StoredPeer> &peers) {
		auto size = quint32();
		stream >> size;
		if (stream.status() != QDataStream::Ok || size > kMaxCount) {
			return false;
		}
		peers.resize(size);
		for (auto &peer : peers) {
			stream >> peer.id >> peer.accessHash;
		}
		return (stream.status() == QDataStream::Ok);
	};
	auto result = std::vector<StoredFilter>(count);
	for (auto &filter : result) {
		auto id = qint32();
		auto index = qint32();
		stream
			>> id
			>> index
			>> filter.title
			>> filter.titleTags
			>> filter.flags
			>> filter.emoji
			>> filter.colorIndex;
		filter.id = id;
		filter.index = index;
		if (!readPeers(filter.always)
			|| !readPeers(filter.pinned)
			|| !readPeers(filter.never)) {
			return {};
		}
	}
	return result;
}

[[nodiscard]] Data::ChatFilter Restore(
		not_null<Main::Session*> session,
		const StoredFilter &stored) {
	const auto owner = &session->data();
	const auto history = [&](const StoredPeer &data) {
		const auto peer = owner->peer(PeerId(data.id));
		if (const auto user = peer->asUser()) {
			if (!user->accessHash()) {
				user->setAccessHash(data.accessHash);
			}
		} else if (const auto channel = peer->asChannel()) {
			if (!channel->accessHash()) {
				channel->setAccessHash(data.accessHash);
			}
		}
		return owner->history(peer);
	};
	auto always = base::flat_set<not_null<History*>>();
	for (const auto &peer : stored.always) {
		always.emplace(history(peer));
	}
	auto pinned = std::vector<not_null<History*>>();
	for (const auto &peer : stored.pinned) {
		pinned.push_back(history(peer));
	}
	auto never = base::flat_set<not_null<History*>>();
	for (const auto &peer : stored.never) {
		never.emplace(history(peer));
	}
	const auto flags = Flags::from_raw(Flags::Type(stored.flags));
	const auto entities = TextUtilities::ConvertTextTagsToEntities(
		TextUtilities::DeserializeTags(
			stored.titleTags,
			stored.title.size()));
	return Data::ChatFilter(
		stored.id,
		{
			.text = { stored.title, entities },
			.isStatic = bool(flags & Flag::StaticTitle),
		},
		stored.emoji,
		((stored.colorIndex >= 0)
			? std::make_optional(uint8(stored.colorIndex))
			: std::nullopt),
		flags,
		std::move(always),
		std::move(pinned),
		std::move(never));
}

[[nodiscard]] ServerState ReadServerState(not_null<Main::Session*> session) {
	auto result = ServerState();
	const auto bytes = session->local().readPref<QByteArray>(kServerPref);
	if (bytes.isEmpty()) {
		return result;
	}
	auto stream = QDataStream(bytes);
	stream.setVersion(QDataStream::Qt_5_1);
	auto version = qint32();
	auto nextId = qint32();
	auto count = quint32();
	stream >> version >> nextId >> count;
	if (stream.status() != QDataStream::Ok
		|| version != kVersion
		|| count > kMaxCount) {
		return result;
	}
	result.nextId = nextId;
	result.folders.resize(count);
	for (auto &folder : result.folders) {
		auto id = qint32();
		stream >> folder.name >> id >> folder.seen >> folder.pending;
		folder.id = id;
	}
	if (stream.status() != QDataStream::Ok) {
		return ServerState();
	}
	return result;
}

void WriteServerState(
		not_null<Main::Session*> session,
		const ServerState &state) {
	auto bytes = QByteArray();
	auto stream = QDataStream(&bytes, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_1);
	stream
		<< kVersion
		<< qint32(state.nextId)
		<< quint32(state.folders.size());
	for (const auto &folder : state.folders) {
		stream
			<< folder.name
			<< qint32(folder.id)
			<< folder.seen
			<< folder.pending;
	}
	session->local().writePref<QByteArray>(kServerPref, bytes);
}

void AddResolved(
		not_null<Main::Session*> session,
		FilterId id,
		const QString &link,
		not_null<PeerData*> peer) {
	const auto filters = &session->data().chatsFilters();
	const auto &list = filters->list();
	const auto i = ranges::find(list, id, &Data::ChatFilter::id);
	if (i != end(list)) {
		const auto history = session->data().history(peer);
		if (!i->always().contains(history)) {
			auto always = i->always();
			always.emplace(history);
			filters->set(Data::ChatFilter(
				id,
				i->title(),
				i->iconEmoji(),
				i->colorIndex(),
				i->flags(),
				std::move(always),
				i->pinned(),
				i->never()));
		}
	}
	auto state = ReadServerState(session);
	const auto j = ranges::find(state.folders, id, &ServerFolderState::id);
	if (j != end(state.folders) && j->pending.removeOne(link)) {
		WriteServerState(session, state);
	}
}

void ApplyServerFolders(
		not_null<Main::Session*> session,
		const std::vector<ServerFolder> &folders) {
	const auto filters = &session->data().chatsFilters();
	auto state = ReadServerState(session);
	for (const auto &folder : folders) {
		auto i = ranges::find(
			state.folders,
			folder.name,
			&ServerFolderState::name);
		if (i == end(state.folders)) {
			const auto id = HasFolderNamed(session, folder.name)
				? FilterId()
				: state.nextId++;
			if (id) {
				filters->set(Data::ChatFilter(
					id,
					{ .text = { folder.name } },
					QString(),
					std::nullopt,
					TypeFlags(folder.type),
					{},
					{},
					{}));
			}
			state.folders.push_back({ .name = folder.name, .id = id });
			i = end(state.folders) - 1;
		}
		if (!i->id) {
			continue;
		}
		for (const auto &link : folder.chats) {
			if (!i->seen.contains(link)) {
				i->seen.push_back(link);
				i->pending.push_back(link);
			}
		}
	}
	WriteServerState(session, state);
	ResolvePendingChats(session);
}

[[nodiscard]] FilterId TakeNextId(
		not_null<Main::Session*> session,
		ServerState &state) {
	const auto &list = session->data().chatsFilters().list();
	while (ranges::contains(list, state.nextId, &Data::ChatFilter::id)) {
		++state.nextId;
	}
	return state.nextId++;
}

[[nodiscard]] QString ShareLink(
		const Data::ChatFilter &filter,
		int *skipped) {
	auto chats = QJsonArray();
	for (const auto &history : filter.always()) {
		const auto &username = history->peer->username();
		if (username.isEmpty()) {
			++*skipped;
		} else {
			chats.push_back(username);
		}
	}
	const auto json = QJsonDocument(QJsonObject{
		{ u"name"_q, filter.titleText().text },
		{ u"type"_q, TypeNames(filter.flags()) },
		{ u"chats"_q, chats },
	}).toJson(QJsonDocument::Compact);
	const auto encoded = json.toBase64(
		QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
	const auto result = QString::fromLatin1(kFolderLink)
		+ QString::fromLatin1(encoded);
	return (chats.size() > kMaxSharedChats || result.size() > kMaxSharedLink)
		? QString()
		: result;
}

[[nodiscard]] std::optional<ServerFolder> ParseSharedFolder(
		const QString &query) {
	static const auto username = QRegularExpression(
		u"^[a-zA-Z0-9_]{1,64}$"_q);
	const auto params = qthelp::url_parse_params(
		query,
		qthelp::UrlParamNameTransform::ToLower);
	const auto bytes = QByteArray::fromBase64(
		params.value(u"data"_q).toLatin1(),
		QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
	const auto object = QJsonDocument::fromJson(bytes).object();
	auto result = ServerFolder{
		.name = object.value(u"name"_q).toString().trimmed().left(
			kMaxSharedTitle),
		.type = object.value(u"type"_q).toString(),
	};
	for (const auto &chat : object.value(u"chats"_q).toArray()) {
		const auto name = chat.toString();
		if (username.match(name).hasMatch()
			&& result.chats.size() < kMaxSharedChats) {
			result.chats.push_back(u"https://t.me/"_q + name);
		}
	}
	if (result.name.isEmpty()
		|| (!TypeFlags(result.type) && result.chats.isEmpty())) {
		return std::nullopt;
	}
	return result;
}

void ImportFolder(
		not_null<Main::Session*> session,
		const ServerFolder &folder) {
	auto state = ReadServerState(session);
	const auto id = TakeNextId(session, state);
	session->data().chatsFilters().set(Data::ChatFilter(
		id,
		{ .text = { folder.name } },
		QString(),
		std::nullopt,
		TypeFlags(folder.type),
		{},
		{},
		{}));
	state.folders.push_back({
		.id = id,
		.seen = folder.chats,
		.pending = folder.chats,
	});
	WriteServerState(session, state);
	ResolvePendingChats(session);
}

} // namespace

FilterId AllocateLocalFilterId(not_null<Main::Session*> session) {
	auto state = ReadServerState(session);
	const auto result = TakeNextId(session, state);
	WriteServerState(session, state);
	return result;
}

void SetupShareLocalFolder(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> window,
		Fn<std::optional<Data::ChatFilter>()> collect) {
	Ui::AddSkip(container);
	const auto button = Settings::AddButtonWithIcon(
		container,
		tr::ayu_ZanjeerFolderShare(),
		st::settingsButtonActive,
		{ &st::settingsFolderShareIcon, Settings::IconType::Simple });
	button->setClickedCallback([=] {
		const auto filter = collect();
		if (!filter) {
			return;
		}
		auto skipped = 0;
		const auto link = ShareLink(*filter, &skipped);
		if (link.isEmpty()) {
			window->showToast(tr::ayu_ZanjeerFolderTooBig(tr::now));
			return;
		}
		QGuiApplication::clipboard()->setText(link);
		window->showToast(skipped
			? tr::ayu_ZanjeerFolderLinkCopiedSkipped(
				tr::now,
				lt_amount,
				QString::number(skipped))
			: tr::ayu_ZanjeerFolderLinkCopied(tr::now));
	});
	Ui::AddSkip(container);
	Ui::AddDividerText(container, tr::ayu_ZanjeerFolderShareAbout());
}

QString ConvertFolderLink(const QString &url) {
	const auto prefix = QString::fromLatin1(kFolderLink).chopped(5);
	return url.startsWith(prefix, Qt::CaseInsensitive)
		? (u"tg://zanjeer_folder?"_q + url.mid(prefix.size()))
		: QString();
}

void ShowImportFolderBox(
		not_null<Window::SessionController*> window,
		const QString &query) {
	const auto folder = ParseSharedFolder(query);
	if (!folder) {
		window->showToast(tr::ayu_ZanjeerFolderBadLink(tr::now));
		return;
	}
	const auto session = &window->session();
	window->show(Ui::MakeConfirmBox({
		.text = tr::ayu_ZanjeerFolderImport(
			tr::now,
			lt_name,
			folder->name,
			lt_amount,
			QString::number(folder->chats.size())),
		.confirmed = [=](Fn<void()> close) {
			ImportFolder(session, *folder);
			window->showToast(tr::ayu_ZanjeerFolderAdded(tr::now));
			close();
		},
		.confirmText = tr::ayu_ZanjeerFolderImportAdd(),
	}));
}

bool IsLocalFilter(FilterId id) {
	return (id >= kFirstLocalId);
}

int LocalFiltersCount(not_null<Main::Session*> session) {
	return int(ranges::count_if(
		session->data().chatsFilters().list(),
		IsLocalFilter,
		&Data::ChatFilter::id));
}

std::vector<Data::ChatFilter> TakeLocalFilters(
		std::vector<Data::ChatFilter> &list) {
	auto result = std::vector<Data::ChatFilter>();
	for (auto i = begin(list); i != end(list);) {
		if (IsLocalFilter(i->id())) {
			result.push_back(std::move(*i));
			i = list.erase(i);
		} else {
			++i;
		}
	}
	return result;
}

void InsertLocalFilters(
		not_null<Main::Session*> session,
		std::vector<Data::ChatFilter> &list,
		std::vector<Data::ChatFilter> &&local) {
	auto indices = base::flat_map<FilterId, int>();
	for (const auto &stored : ReadFilters(session)) {
		indices.emplace(stored.id, stored.index);
	}
	const auto index = [&](const Data::ChatFilter &filter) {
		const auto i = indices.find(filter.id());
		return (i != end(indices))
			? i->second
			: std::numeric_limits<int>::max();
	};
	ranges::sort(local, ranges::less(), index);
	for (auto &filter : local) {
		const auto position = std::min(index(filter), int(list.size()));
		list.insert(begin(list) + position, std::move(filter));
	}
}

void StartFolders(
		not_null<Main::Session*> session,
		rpl::producer<std::vector<ServerFolder>> folders) {
	const auto filters = &session->data().chatsFilters();
	for (const auto &stored : ReadFilters(session)) {
		filters->set(Restore(session, stored));
	}
	const auto loaded = [=] { return filters->loaded(); };
	filters->changed(
	) | rpl::filter(loaded) | rpl::on_next([=] {
		if (!LocalFiltersCount(session)) {
			session->local().clearPref(kFiltersPref);
		} else {
			session->local().writePref<QByteArray>(
				kFiltersPref,
				SerializeFilters(filters->list()));
		}
	}, session->lifetime());

	rpl::combine(
		std::move(folders),
		rpl::single(rpl::empty) | rpl::then(
			filters->changed()
		) | rpl::filter(loaded) | rpl::take(1)
	) | rpl::on_next([=](
			const std::vector<ServerFolder> &list,
			rpl::empty_value) {
		ApplyServerFolders(session, list);
	}, session->lifetime());

	const auto resolve = session->lifetime().make_state<base::Timer>([=] {
		ResolvePendingChats(session);
	});
	session->changes().peerUpdates(
		Data::PeerUpdate::Flag::ChannelAmIn
	) | rpl::filter([](const Data::PeerUpdate &update) {
		return AmIn(update.peer);
	}) | rpl::on_next([=] {
		if (!resolve->isActive()) {
			resolve->callOnce(kResolveDelay);
		}
	}, session->lifetime());
}

void ResolvePendingChats(not_null<Main::Session*> session) {
	auto state = ReadServerState(session);
	const auto &list = session->data().chatsFilters().list();
	auto changed = false;
	for (auto &folder : state.folders) {
		if (!folder.pending.isEmpty()
			&& !ranges::contains(list, folder.id, &Data::ChatFilter::id)) {
			folder.pending.clear();
			changed = true;
		}
	}
	if (changed) {
		WriteServerState(session, state);
	}
	for (const auto &folder : state.folders) {
		for (const auto &link : folder.pending) {
			const auto key = QString::number(session->uniqueId())
				+ u' '
				+ link;
			if (!Resolving.emplace(key).second) {
				continue;
			}
			const auto resolved = [=, id = folder.id](PeerData *peer) {
				Resolving.remove(key);
				if (peer && AmIn(peer)) {
					AddResolved(session, id, link, peer);
				}
			};
			ResolveChatLink(session, link, resolved);
		}
	}
}

} // namespace Zanjeer
