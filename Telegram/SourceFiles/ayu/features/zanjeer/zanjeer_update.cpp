// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/features/zanjeer/zanjeer_update.h"

#include "base/timer.h"
#include "core/application.h"
#include "core/update_checker.h"
#include "lang/lang_keys.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/qt_object_factory.h"
#include "window/window_controller.h"

namespace Zanjeer {
namespace {

constexpr auto kPostpone = 5 * 60 * crl::time(1000);

void ShowRequiredUpdate();

struct State {
	base::Timer postponed{ ShowRequiredUpdate };
	base::weak_qptr<Ui::GenericBox> box;
	rpl::lifetime lifetime;
};

State *Instance = nullptr;

void ShowRequiredUpdate() {
	Instance->postponed.cancel();
	if (Instance->box) {
		return;
	}
	const auto window = Core::App().activePrimaryWindow();
	if (!window) {
		Instance->postponed.callOnce(kPostpone);
		return;
	}
	Instance->box = window->show(Ui::MakeConfirmBox({
		.text = tr::ayu_ZanjeerUpdateRequired(),
		.confirmed = [] {
			Core::checkReadyUpdate();
			Core::Restart();
		},
		.confirmText = tr::ayu_ZanjeerUpdateNow(),
		.cancelText = tr::ayu_ZanjeerUpdateLater(),
		.title = tr::ayu_ZanjeerUpdateRequiredTitle(),
	}));
	if (const auto box = Instance->box.get()) {
		box->boxClosing() | rpl::on_next([] {
			Instance->postponed.callOnce(kPostpone);
		}, box->lifetime());
	}
}

} // namespace

void StartRequiredUpdates() {
	if (Core::UpdaterDisabled() || Instance) {
		return;
	}
	Instance = Ui::CreateChild<State>(QCoreApplication::instance());
	const auto required = [] { return Core::UpdateRequired(); };
	const auto show = [] { ShowRequiredUpdate(); };
	Core::UpdateChecker().ready(
	) | rpl::filter(required) | rpl::on_next(show, Instance->lifetime);
}

} // namespace Zanjeer
