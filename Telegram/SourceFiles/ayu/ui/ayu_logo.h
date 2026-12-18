// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

namespace AyuAssets {

const auto DEFAULT_ICON = u"default"_q;
const auto LIGHT_ICON = u"light"_q;
const auto DARK_ICON = u"dark"_q;
const auto ORANGE_ICON = u"orange"_q;
const auto MONO_ICON = u"mono"_q;

void loadAppIco();
[[nodiscard]] QString appIcoPath();
[[nodiscard]] QString seasonIconPath();
void applyAppIcon();

[[nodiscard]] QImage loadPreview(const QString &name);

[[nodiscard]] QString currentAppLogoName();
[[nodiscard]] QImage currentAppLogo();
[[nodiscard]] QImage currentAppLogoPad();

} // namespace AyuAssets
