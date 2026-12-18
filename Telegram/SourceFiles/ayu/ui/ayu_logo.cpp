// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ui/ayu_logo.h"

#include "ayu/ayu_settings.h"
#include "core/application.h"
#include "main/main_domain.h"
#include "tray.h"
#include "ui/rect.h"
#include "window/main_window.h"

#include "styles/style_ayu_styles.h"

#include <QtCore/QBuffer>

#ifdef Q_OS_WIN
#include "ayu/utils/windows_utils.h"
#endif // Q_OS_WIN

namespace AyuAssets {
namespace {

constexpr auto kLogoSize = 256;
constexpr auto kLogoPadding = 12;
constexpr int kIcoSizes[] = { 16, 24, 32, 48, 64, 128, 256 };

const auto kSeasonIcon = u"season"_q;

QString LastLoadedName;
int LastLoadedGeneration = 0;
QImage LastLoaded;
QImage LastLoadedPad;

[[nodiscard]] QString EffectiveIcon() {
	const auto &settings = AyuSettings::getInstance();
	return (settings.seasonIcon() && QFile::exists(seasonIconPath()))
		? kSeasonIcon
		: settings.appIcon();
}

[[nodiscard]] QImage CreateImage(
		const QString &name,
		const QSize resultImageSize,
		const int padding = 0) {
	const auto source = (name == kSeasonIcon)
		? QImage(seasonIconPath())
		: QImage(u":/gui/art/ayu/%1/app.png"_q.arg(name));
	if (source.isNull()) {
		return {};
	}
	const auto iconSize = resultImageSize.shrunkBy(
		QMargins(padding, padding, padding, padding));
	const auto iconRect = QRect(
		padding,
		padding,
		iconSize.width(),
		iconSize.height());
	const auto loaded = source.scaled(
		iconSize,
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation);
	auto res = QImage(
		resultImageSize * style::DevicePixelRatio(),
		QImage::Format_ARGB32_Premultiplied);
	res.setDevicePixelRatio(style::DevicePixelRatio());
	res.fill(Qt::transparent);
	{
		auto p = QPainter(&res);
		p.drawImage(iconRect, loaded);
	}
	return res;
}

[[nodiscard]] QByteArray IcoFromImage(const QImage &image) {
	auto pngs = std::vector<QByteArray>();
	for (const auto size : kIcoSizes) {
		auto png = QByteArray();
		auto buffer = QBuffer(&png);
		buffer.open(QIODevice::WriteOnly);
		image.scaled(
			size,
			size,
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation).save(&buffer, "PNG");
		pngs.push_back(png);
	}
	auto result = QByteArray();
	auto stream = QDataStream(&result, QIODevice::WriteOnly);
	stream.setByteOrder(QDataStream::LittleEndian);
	stream << quint16(0) << quint16(1) << quint16(pngs.size());
	auto offset = quint32(6 + 16 * pngs.size());
	auto index = 0;
	for (const auto size : kIcoSizes) {
		const auto &png = pngs[index++];
		const auto side = quint8((size < 256) ? size : 0);
		stream
			<< side
			<< side
			<< quint8(0)
			<< quint8(0)
			<< quint16(1)
			<< quint16(32)
			<< quint32(png.size())
			<< offset;
		offset += png.size();
	}
	for (const auto &png : pngs) {
		stream.writeRawData(png.constData(), png.size());
	}
	return result;
}

void LoadIcons() {
	const auto name = EffectiveIcon();
	if (LastLoadedName != name) {
		LastLoadedName = name;
		LastLoaded = CreateImage(name, Size(kLogoSize));
		LastLoadedPad = CreateImage(name, Size(kLogoSize), kLogoPadding);
	}
}

} // namespace

QString appIcoPath() {
	return cWorkingDir()
		+ u"tdata/ZanjeerGram-"_q
		+ EffectiveIcon()
		+ u".ico"_q;
}

QString seasonIconPath() {
	return cWorkingDir() + u"tdata/zanjeer_season.png"_q;
}

void loadAppIco() {
	const auto name = EffectiveIcon();
	const auto iconPath = appIcoPath();

	auto f = QFile(iconPath);
	if (f.exists()) {
		f.setPermissions(QFile::WriteOther);
		f.remove();
	}
	f.close();
	if (name != kSeasonIcon) {
		QFile::copy(u":/gui/art/ayu/%1/app_icon.ico"_q.arg(name), iconPath);
	} else if (f.open(QIODevice::WriteOnly)) {
		f.write(IcoFromImage(QImage(seasonIconPath())));
	}
}

void applyAppIcon() {
	LastLoadedName = QString();
	++LastLoadedGeneration;
#ifdef Q_OS_WIN
	loadAppIco();
	reloadAppIconFromTaskBar();
#endif // Q_OS_WIN

	Window::OverrideApplicationIcon(currentAppLogo());
	Core::App().refreshApplicationIcon();
	Core::App().tray().updateIconCounters();
	Core::App().domain().notifyUnreadBadgeChanged();
}

QImage loadPreview(const QString &name) {
	return CreateImage(
		name,
		Size(st::iconPickerIconSize),
		st::iconPickerImagePadding);
}

QString currentAppLogoName() {
	LoadIcons();
	return LastLoadedName + u'/' + QString::number(LastLoadedGeneration);
}

QImage currentAppLogo() {
	LoadIcons();
	return LastLoaded;
}

QImage currentAppLogoPad() {
	LoadIcons();
	return LastLoadedPad;
}

} // namespace AyuAssets
