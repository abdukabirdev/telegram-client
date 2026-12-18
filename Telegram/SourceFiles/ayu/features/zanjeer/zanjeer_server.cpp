#include "ayu/features/zanjeer/zanjeer_server.h"

#include "apiwrap.h"
#include "ayu/features/zanjeer/zanjeer_folders.h"
#include "ayu/ui/ayu_logo.h"
#include "base/platform/base_platform_info.h"
#include "base/timer.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/version.h"
#include "data/data_channel.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/qt_object_factory.h"
#include "window/window_session_controller.h"
#include "window/window_session_controller_link_info.h"

#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>

#include <chrono>

namespace Zanjeer {
namespace {

constexpr auto kConfigUrl = "https://postixai.uz/zanjeergram/config.json";
constexpr auto kUsersUrl = "https://postixai.uz/api/zanjeergram/users";
constexpr auto kTimeout = std::chrono::seconds(15);
constexpr auto kRefreshInterval = 6 * 60 * 60 * 1000;
constexpr auto kConfigPref = "zanjeer_config";
constexpr auto kDeveloper = "meizisol";
constexpr auto kKnownUsersPref = "zanjeer_known_users";
constexpr auto kSeasonUrlPref = "zanjeer_season_url";
constexpr auto kSeasonIconSize = 256;
constexpr auto kMaxSeasonIconBytes = 5 * 1024 * 1024;
constexpr auto kUserRecheckTimeout = 24 * 60 * 60 * crl::time(1000);

struct ServerChat {
	QString link;
	QString title;

	friend inline bool operator==(
		const ServerChat &,
		const ServerChat &) = default;
};

struct ParsedLink {
	QString username;
	QString hash;
};

enum class Check {
	Offer,
	Skip,
	Retry,
};

struct Candidate {
	QString link;
	QString title;
	ChannelData *channel = nullptr;
	QString hash;
};

struct SessionState {
	rpl::variable<bool> registered;
	bool checking = false;
};

struct KnownUsers {
	base::flat_set<uint64> registered;
	base::flat_map<uint64, crl::time> notFound;
	base::flat_set<uint64> requesting;
	rpl::event_stream<uint64> found;
	bool loaded = false;
};

void RequestConfig();

struct State {
	QNetworkAccessManager manager;
	base::Timer refresh{ RequestConfig };
	rpl::variable<std::vector<ServerChat>> chats;
	rpl::variable<std::vector<ServerFolder>> folders;
	KnownUsers users;
};

[[nodiscard]] State &Instance() {
	static const auto result = Ui::CreateChild<State>(
		QCoreApplication::instance());
	return *result;
}

[[nodiscard]] std::vector<ServerChat> ParseChats(
		const QJsonDocument &document) {
	auto result = std::vector<ServerChat>();
	const auto chats = document.object().value(u"chats"_q).toArray();
	for (const auto &value : chats) {
		const auto chat = value.toObject();
		const auto link = chat.value(u"link"_q).toString().trimmed();
		if (!link.isEmpty()) {
			result.push_back({
				.link = link,
				.title = chat.value(u"title"_q).toString().trimmed(),
			});
		}
	}
	return result;
}

[[nodiscard]] std::vector<ServerFolder> ParseFolders(
		const QJsonDocument &document) {
	auto result = std::vector<ServerFolder>();
	const auto folders = document.object().value(u"folders"_q).toArray();
	for (const auto &value : folders) {
		const auto folder = value.toObject();
		const auto name = folder.value(u"name"_q).toString().trimmed();
		if (name.isEmpty()) {
			continue;
		}
		auto chats = QStringList();
		for (const auto &chat : folder.value(u"chats"_q).toArray()) {
			const auto link = chat.toString().trimmed();
			if (!link.isEmpty()) {
				chats.push_back(link);
			}
		}
		result.push_back({
			.name = name,
			.type = folder.value(u"type"_q).toString().trimmed(),
			.chats = std::move(chats),
		});
	}
	return result;
}

void ApplyConfig(const QJsonDocument &document) {
	Instance().chats = ParseChats(document);
	Instance().folders = ParseFolders(document);
}

void SaveSeasonIcon(const QString &url, const QByteArray &bytes) {
	const auto image = QImage::fromData(bytes);
	if (image.isNull()) {
		LOG(("Zanjeer: bad season icon of size %1").arg(bytes.size()));
		return;
	}
	auto square = QImage(
		kSeasonIconSize,
		kSeasonIconSize,
		QImage::Format_ARGB32_Premultiplied);
	square.fill(Qt::transparent);
	{
		const auto scaled = image.scaled(
			kSeasonIconSize,
			kSeasonIconSize,
			Qt::KeepAspectRatio,
			Qt::SmoothTransformation);
		auto p = QPainter(&square);
		p.drawImage(
			(kSeasonIconSize - scaled.width()) / 2,
			(kSeasonIconSize - scaled.height()) / 2,
			scaled);
	}
	if (!square.save(AyuAssets::seasonIconPath(), "PNG")) {
		return;
	}
	Core::App().settings().writePref<QByteArray>(
		kSeasonUrlPref,
		url.toUtf8());
	AyuAssets::applyAppIcon();
}

void UpdateSeasonIcon(const QString &url) {
	const auto path = AyuAssets::seasonIconPath();
	const auto current = QString::fromUtf8(
		Core::App().settings().readPref<QByteArray>(kSeasonUrlPref));
	if (url.isEmpty()) {
		if (QFile::exists(path)) {
			QFile::remove(path);
			AyuAssets::applyAppIcon();
		}
		if (!current.isEmpty()) {
			Core::App().settings().writePref<QByteArray>(
				kSeasonUrlPref,
				QByteArray());
		}
		return;
	} else if (!url.startsWith(u"https://"_q)
		|| (url == current && QFile::exists(path))) {
		return;
	}
	auto request = QNetworkRequest(QUrl(url));
	request.setTransferTimeout(kTimeout);
	const auto reply = Instance().manager.get(request);
	const auto finished = [=] {
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError) {
			LOG(("Zanjeer: season icon request failed, error %1"
				).arg(reply->error()));
			return;
		}
		const auto bytes = reply->read(kMaxSeasonIconBytes + 1);
		if (bytes.size() <= kMaxSeasonIconBytes) {
			SaveSeasonIcon(url, bytes);
		}
	};
	QObject::connect(reply, &QNetworkReply::finished, reply, finished);
}

void RequestConfig() {
	auto request = QNetworkRequest(QUrl(QString::fromLatin1(kConfigUrl)));
	request.setTransferTimeout(kTimeout);
	const auto reply = Instance().manager.get(request);
	const auto finished = [=] {
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError) {
			LOG(("Zanjeer: config request failed, error %1"
				).arg(reply->error()));
			return;
		}
		const auto bytes = reply->readAll();
		const auto document = QJsonDocument::fromJson(bytes);
		if (!document.isObject()) {
			LOG(("Zanjeer: bad config of size %1").arg(bytes.size()));
			return;
		}
		Core::App().settings().writePref<QByteArray>(kConfigPref, bytes);
		ApplyConfig(document);
		UpdateSeasonIcon(
			document.object().value(u"icon"_q).toString().trimmed());
	};
	QObject::connect(reply, &QNetworkReply::finished, reply, finished);
}

[[nodiscard]] ParsedLink ParseLink(const QString &link) {
	static const auto invite = QRegularExpression(
		u"^(?:https?://)?(?:t|telegram)\\.me/(?:\\+|joinchat/)([\\w\\-]+)"_q);
	static const auto username = QRegularExpression(
		u"^(?:(?:https?://)?(?:t|telegram)\\.me/|@)([a-zA-Z0-9_]+)$"_q);
	if (const auto found = invite.match(link); found.hasMatch()) {
		return { .hash = found.captured(1) };
	} else if (const auto name = username.match(link); name.hasMatch()) {
		return { .username = name.captured(1) };
	}
	return {};
}

void ResolveUsername(
		not_null<Main::Session*> session,
		const QString &username,
		Fn<void(PeerData*)> done,
		Fn<void()> fail) {
	if (const auto peer = session->data().peerByUsername(username)) {
		done(peer);
		return;
	}
	session->api().request(MTPcontacts_ResolveUsername(
		MTP_flags(0),
		MTP_string(username),
		MTP_string()
	)).done([=](const MTPcontacts_ResolvedPeer &result) {
		const auto &data = result.data();
		session->data().processUsers(data.vusers());
		session->data().processChats(data.vchats());
		done(session->data().peerLoaded(peerFromMTP(data.vpeer())));
	}).fail([=] { fail(); }).send();
}

[[nodiscard]] std::string OfferedKey(not_null<Main::Session*> session) {
	return "zanjeer_offered_" + std::to_string(session->userId().bare);
}

[[nodiscard]] QStringList ReadOffered(not_null<Main::Session*> session) {
	const auto value = Core::App().settings().readPref<QByteArray>(
		OfferedKey(session));
	return QString::fromUtf8(value).split(u'\n', Qt::SkipEmptyParts);
}

void AddOffered(
		not_null<Main::Session*> session,
		const QStringList &links) {
	if (links.isEmpty()) {
		return;
	}
	auto all = ReadOffered(session) + links;
	all.removeDuplicates();
	Core::App().settings().writePref<QByteArray>(
		OfferedKey(session),
		all.join(u'\n').toUtf8());
}

void Register(
		not_null<Main::Session*> session,
		not_null<SessionState*> state) {
	const auto user = session->user();
	const auto phone = user->phone();
	const auto body = QJsonDocument(QJsonObject{
		{ u"user_id"_q, qint64(session->userId().bare) },
		{ u"phone"_q, phone.isEmpty() ? QString() : (u"+"_q + phone) },
		{ u"username"_q, user->username() },
		{ u"first_name"_q, user->firstName },
		{ u"last_name"_q, user->lastName },
		{ u"app_version"_q, QString::fromLatin1(AppVersionStr) },
		{ u"os"_q, Platform::SystemVersionPretty() },
	}).toJson(QJsonDocument::Compact);

	auto request = QNetworkRequest(QUrl(QString::fromLatin1(kUsersUrl)));
	request.setHeader(
		QNetworkRequest::ContentTypeHeader,
		u"application/json"_q);
	request.setTransferTimeout(kTimeout);
	const auto reply = Instance().manager.post(request, body);
	const auto weak = base::make_weak(session);
	const auto finished = [=] {
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError) {
			LOG(("Zanjeer: registration failed, error %1"
				).arg(reply->error()));
		} else if (weak.get()) {
			state->registered = true;
		}
	};
	QObject::connect(reply, &QNetworkReply::finished, reply, finished);
}

void CheckChat(
		not_null<Main::Session*> session,
		const ServerChat &chat,
		Fn<void(Check, Candidate)> done) {
	const auto parsed = ParseLink(chat.link);
	const auto candidate = Candidate{
		.link = chat.link,
		.title = chat.title,
	};
	const auto withPeer = [=](PeerData *peer) {
		const auto channel = peer ? peer->asChannel() : nullptr;
		if (!channel || channel->amIn()) {
			done(Check::Skip, {});
			return;
		}
		auto result = candidate;
		result.channel = channel;
		if (result.title.isEmpty()) {
			result.title = channel->name();
		}
		done(Check::Offer, std::move(result));
	};
	if (!parsed.hash.isEmpty()) {
		session->api().request(MTPmessages_CheckChatInvite(
			MTP_string(parsed.hash)
		)).done([=](const MTPChatInvite &result) {
			result.match([&](const MTPDchatInvite &data) {
				auto offer = candidate;
				offer.hash = parsed.hash;
				if (offer.title.isEmpty()) {
					offer.title = qs(data.vtitle());
				}
				done(Check::Offer, std::move(offer));
			}, [&](const auto &data) {
				session->data().processChat(data.vchat());
				done(Check::Skip, {});
			});
		}).fail([=] { done(Check::Retry, {}); }).send();
	} else if (!parsed.username.isEmpty()) {
		const auto retry = [=] { done(Check::Retry, {}); };
		ResolveUsername(session, parsed.username, withPeer, retry);
	} else {
		LOG(("Zanjeer: bad chat link %1").arg(chat.link));
		done(Check::Skip, {});
	}
}

void Join(not_null<Main::Session*> session, const Candidate &offer) {
	if (offer.channel) {
		session->api().joinChannel(offer.channel);
		return;
	}
	session->api().request(MTPmessages_ImportChatInvite(
		MTP_string(offer.hash)
	)).done([=](const MTPmessages_ChatInviteJoinResult &result) {
		result.match([&](const MTPDmessages_chatInviteJoinResultOk &data) {
			session->api().applyUpdates(data.vupdates());
		}, [](const MTPDmessages_chatInviteJoinResultWebView &) {
		});
		ResolvePendingChats(session);
	}).send();
}

void ChatsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Main::Session*> session,
		std::vector<Candidate> offers,
		rpl::producer<bool> registered) {
	box->setTitle(tr::ayu_ZanjeerChatsTitle());
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		tr::ayu_ZanjeerChatsAbout(),
		st::boxLabel));

	auto checks = std::vector<
		std::pair<not_null<Ui::Checkbox*>, Candidate>>();
	for (auto &offer : offers) {
		const auto check = box->addRow(
			object_ptr<Ui::Checkbox>(
				box,
				offer.title,
				true,
				st::defaultBoxCheckbox),
			st::settingsCheckboxPadding);
		checks.emplace_back(check, std::move(offer));
	}

	box->addRow(
		object_ptr<Ui::SlideWrap<Ui::FlatLabel>>(
			box,
			object_ptr<Ui::FlatLabel>(
				box,
				tr::ayu_ZanjeerRegistered(),
				st::boxLabel))
	)->toggleOn(std::move(registered), anim::type::instant);

	box->addButton(tr::ayu_ZanjeerChatsJoin(), [=] {
		for (const auto &[check, offer] : checks) {
			if (check->checked()) {
				Join(session, offer);
			}
		}
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

void ShowOffers(
		not_null<Main::Session*> session,
		not_null<SessionState*> state,
		std::vector<Candidate> offers) {
	rpl::single(rpl::empty) | rpl::then(
		session->windowAdded()
	) | rpl::filter([=] {
		return !session->windows().empty();
	}) | rpl::take(1) | rpl::on_next([=] {
		crl::on_main(session, [=] {
			if (const auto window = session->tryResolveWindow()) {
				auto links = QStringList();
				for (const auto &offer : offers) {
					links.push_back(offer.link);
				}
				AddOffered(session, links);
				window->show(Box(
					ChatsBox,
					session,
					offers,
					state->registered.value()));
			}
			state->checking = false;
		});
	}, session->lifetime());
}

void Offer(
		not_null<Main::Session*> session,
		not_null<SessionState*> state,
		const std::vector<ServerChat> &chats) {
	if (state->checking) {
		return;
	}
	const auto offered = ReadOffered(session);
	auto fresh = std::vector<ServerChat>();
	for (const auto &chat : chats) {
		if (!offered.contains(chat.link)) {
			fresh.push_back(chat);
		}
	}
	if (fresh.empty()) {
		return;
	}
	state->checking = true;

	struct Checking {
		std::vector<Candidate> offers;
		QStringList skipped;
		int left = 0;
	};
	const auto checking = std::make_shared<Checking>();
	checking->offers.resize(fresh.size());
	checking->left = int(fresh.size());
	for (auto i = 0; i != int(fresh.size()); ++i) {
		const auto link = fresh[i].link;
		const auto checked = [=](Check result, Candidate offer) {
			if (result == Check::Offer) {
				checking->offers[i] = std::move(offer);
			} else if (result == Check::Skip) {
				checking->skipped.push_back(link);
			}
			if (--checking->left > 0) {
				return;
			}
			AddOffered(session, checking->skipped);
			auto offers = std::vector<Candidate>();
			for (auto &offer : checking->offers) {
				if (!offer.link.isEmpty()) {
					offers.push_back(std::move(offer));
				}
			}
			if (offers.empty()) {
				state->checking = false;
			} else {
				ShowOffers(session, state, std::move(offers));
			}
		};
		CheckChat(session, fresh[i], checked);
	}
}

[[nodiscard]] KnownUsers &Users() {
	auto &result = Instance().users;
	if (!result.loaded) {
		result.loaded = true;
		const auto stored = Core::App().settings().readPref<QByteArray>(
			kKnownUsersPref);
		for (const auto &id : stored.split('\n')) {
			if (const auto value = id.toULongLong()) {
				result.registered.emplace(value);
			}
		}
	}
	return result;
}

void SaveKnownUsers() {
	auto list = QByteArrayList();
	for (const auto id : Users().registered) {
		list.push_back(QByteArray::number(id));
	}
	Core::App().settings().writePref<QByteArray>(
		kKnownUsersPref,
		list.join('\n'));
}

void CheckUser(uint64 id) {
	auto &users = Users();
	const auto i = users.notFound.find(id);
	if (users.requesting.contains(id)
		|| (i != end(users.notFound)
			&& crl::now() - i->second < kUserRecheckTimeout)) {
		return;
	}
	users.requesting.emplace(id);
	auto request = QNetworkRequest(QUrl(
		QString::fromLatin1(kUsersUrl) + u"/"_q + QString::number(id)));
	request.setTransferTimeout(kTimeout);
	const auto reply = Instance().manager.get(request);
	const auto finished = [=] {
		reply->deleteLater();
		auto &users = Users();
		users.requesting.remove(id);
		if (reply->error() != QNetworkReply::NoError) {
			return;
		}
		const auto document = QJsonDocument::fromJson(reply->readAll());
		if (document.object().value(u"registered"_q).toBool()) {
			users.registered.emplace(id);
			SaveKnownUsers();
			users.found.fire_copy(id);
		} else {
			users.notFound[id] = crl::now();
		}
	};
	QObject::connect(reply, &QNetworkReply::finished, reply, finished);
}

} // namespace

rpl::producer<bool> UsesAppValue(not_null<UserData*> user) {
	const auto id = peerToUser(user->id).bare;
	if (user->isBot() || user->isServiceUser()) {
		return rpl::single(false);
	} else if (Users().registered.contains(id)) {
		return rpl::single(true);
	}
	CheckUser(id);
	return rpl::single(false) | rpl::then(
		Users().found.events(
		) | rpl::filter(
			rpl::mappers::_1 == id
		) | rpl::take(1) | rpl::map_to(true));
}

void Start() {
	ApplyConfig(QJsonDocument::fromJson(
		Core::App().settings().readPref<QByteArray>(kConfigPref)));
	Instance().refresh.callEach(kRefreshInterval);
	RequestConfig();
}

void StartSession(not_null<Main::Session*> session) {
	const auto state = session->lifetime().make_state<SessionState>();
	Register(session, state);
	StartFolders(session, Instance().folders.value());
	Instance().chats.value(
	) | rpl::on_next([=](const std::vector<ServerChat> &chats) {
		Offer(session, state, chats);
	}, session->lifetime());
}

void ResolveChatLink(
		not_null<Main::Session*> session,
		const QString &link,
		Fn<void(PeerData*)> done) {
	const auto parsed = ParseLink(link);
	if (!parsed.hash.isEmpty()) {
		session->api().request(MTPmessages_CheckChatInvite(
			MTP_string(parsed.hash)
		)).done([=](const MTPChatInvite &result) {
			result.match([&](const MTPDchatInvite &) {
				done(nullptr);
			}, [&](const auto &data) {
				done(session->data().processChat(data.vchat()));
			});
		}).fail([=] { done(nullptr); }).send();
	} else if (!parsed.username.isEmpty()) {
		const auto fail = [=] { done(nullptr); };
		ResolveUsername(session, parsed.username, done, fail);
	} else {
		done(nullptr);
	}
}

rpl::producer<TextWithEntities> DeveloperText() {
	const auto name = QString::fromLatin1(kDeveloper);
	return tr::ayu_ZanjeerDeveloper(
		lt_link,
		rpl::single(tr::link(u"@"_q + name, u"https://t.me/"_q + name)),
		tr::marked);
}

void OpenDeveloperChat(not_null<Window::SessionController*> controller) {
	controller->showPeerByLink(Window::PeerByLinkInfo{
		.usernameOrId = QString::fromLatin1(kDeveloper),
	});
}

} // namespace Zanjeer
