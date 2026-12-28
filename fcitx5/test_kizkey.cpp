#include <fcitx-utils/utf8.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>

#include <stdexcept>
#include <string>

namespace {
using namespace fcitx;

class TestContext final : public InputContext {
public:
    explicit TestContext(InputContextManager &manager) : InputContext(manager) { created(); }
    ~TestContext() override { destroy(); }

    const char *frontend() const override { return "kizkey-test"; }

    bool press(const char *key) {
        KeyEvent event(this, Key(key));
        return keyEvent(event);
    }

    void setText(const std::string &text) {
        const auto length = utf8::length(text);
        surroundingText().setText(text, length, length);
        updateSurroundingText();
    }

    std::string committed;

private:
    void commitStringImpl(const std::string &text) override { committed += text; }
    void deleteSurroundingTextImpl(int, unsigned int) override {}
    void forwardKeyImpl(const ForwardKeyEvent &) override {}
    void updatePreeditImpl() override {}
};

void require(bool condition, const char *message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main(int argc, char **argv) {
    fcitx::Instance instance(argc, argv);
    instance.addonManager().registerDefaultLoader(nullptr);
    instance.initialize();
    require(instance.addonManager().addon("kizkey"), "Kizkey did not load");

    constexpr auto trigger = "Control+Alt+period";
    // Hazkey filters unhandled shortcuts in the input method phase.
    const auto inputMethod = instance.watchEvent<EventType::InputContextKeyEvent>(
        EventWatcherPhase::InputMethod, [key = Key(trigger)](KeyEvent &event) {
            if (!event.isRelease() && event.key().check(key)) {
                event.filter();
            }
        });

    TestContext context(instance.inputContextManager());
    context.setCapabilityFlags(CapabilityFlag::SurroundingText);
    context.focusIn();
    context.setText("設定は configuration");

    require(context.press(trigger), "No completion mode after the trigger");
    context.setText("設定は configuration");
    auto profiles = context.inputPanel().candidateList();
    require(profiles && profiles->size() == 1 &&
            profiles->candidate(0).text().toString() == "nixos", "Missing NixOS profile");
    require(context.press("1"), "Profile selection was not handled");
    context.setText("設定は configuration");
    auto suggestions = context.inputPanel().candidateList();
    require(suggestions && suggestions->size() == 1 &&
            suggestions->candidate(0).text().toString() == "configuration.nix",
            "Missing completion candidate");
    require(context.committed.empty(), "Selecting a profile committed text");

    context.setText("別の行 configuration");
    require(!context.inputPanel().candidateList(), "Stale suggestions stayed visible");
    require(context.press(trigger) && context.press("1"), "Could not reopen completion");
    suggestions->candidate(0).select(&context);
    require(context.committed.empty(), "A stale candidate committed text");
    require(context.press("Return") && context.committed == ".nix", "Wrong committed suffix");
    require(!context.inputPanel().candidateList(), "Completion did not close after selection");

    context.setCapabilityFlags(CapabilityFlags(CapabilityFlag::SurroundingText) |
                               CapabilityFlag::Password);
    context.setText("configuration");
    require(!context.press(trigger) && !context.inputPanel().candidateList(),
            "Completion opened in a password field");

    context.setCapabilityFlags(CapabilityFlag::SurroundingText);
    context.inputPanel().setClientPreedit(Text("変換中"));
    require(!context.press(trigger) && context.inputPanel().clientPreedit().toString() == "変換中",
            "Completion interfered with preedit");
    context.inputPanel().setClientPreedit(Text());

    require(context.press(trigger) && context.press("Escape") &&
            !context.inputPanel().candidateList(), "Escape did not dismiss completion");
}
