#include <fcitx-utils/key.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/addonfactory.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <pybind11/embed.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace py = pybind11;
using namespace fcitx;

const Key triggerKey("Control+Alt+period");
const KeyList selectionKeys{Key("1"), Key("2"), Key("3"), Key("4"), Key("5"),
                            Key("6"), Key("7"), Key("8"), Key("9")};

struct Suggestion {
    std::string suffix;
    std::string phrase;
};

struct ProfileSuggestions {
    std::string name;
    std::vector<Suggestion> suggestions;
};

void initializePython() {
    if (Py_IsInitialized()) {
        return;
    }

    PyConfig config;
    PyConfig_InitIsolatedConfig(&config);
    config.install_signal_handlers = 0;
    config.site_import = 0;
    config.write_bytecode = 0;
    const auto status =
        PyConfig_SetBytesString(&config, &config.program_name, KIZKEY_PYTHON);
    if (PyStatus_Exception(status)) {
        PyConfig_Clear(&config);
        throw std::runtime_error("Could not configure the Kizkey interpreter");
    }
    py::initialize_interpreter(&config, 0, nullptr, false);
    PyEval_SaveThread();
}

class Completion {
public:
    Completion() {
        try {
            initializePython();
        } catch (const std::exception &) {
            FCITX_ERROR() << "Kizkey could not initialize Python";
            return;
        }

        const py::gil_scoped_acquire gil;
        try {
            const auto userProfiles =
                StandardPaths::global().userDirectory(StandardPathsType::PkgConfig) /
                "kizkey/profiles.json";
            const auto path = std::filesystem::exists(userProfiles)
                                  ? userProfiles
                                  : std::filesystem::path(KIZKEY_PROFILES);
            // The installed CLI and the addon use the same completion function.
            const auto script = py::module_::import("runpy").attr("run_path")(KIZKEY_CLI);
            profiles_ = script["load_profiles"](path.string());
            complete_ = script["completions"];
        } catch (const std::exception &) {
            FCITX_ERROR() << "Kizkey could not load its completion profiles";
        }
    }

    ~Completion() {
        if (profiles_ || complete_) {
            const py::gil_scoped_acquire gil;
            profiles_ = py::object();
            complete_ = py::object();
        }
    }

    std::vector<ProfileSuggestions> find(const std::string &prefix) const {
        if (!complete_) {
            return {};
        }

        const py::gil_scoped_acquire gil;
        try {
            std::vector<ProfileSuggestions> matches;
            const py::str text(prefix);
            for (const auto &profile : profiles_) {
                const auto suggestions = complete_(text, profile);
                if (py::len(suggestions) == 0) {
                    continue;
                }

                ProfileSuggestions match{profile.attr("name").cast<std::string>(), {}};
                for (const auto &suggestion : suggestions) {
                    match.suggestions.push_back({suggestion["append"].cast<std::string>(),
                                                 suggestion["phrase"].cast<std::string>()});
                }
                matches.push_back(std::move(match));
            }
            return matches;
        } catch (const std::exception &) {
            return {};
        }
    }

private:
    py::object profiles_;
    py::object complete_;
};

bool canComplete(const InputContext &context) {
    const auto flags = context.capabilityFlags();
    return context.hasFocus() && flags.test(CapabilityFlag::SurroundingText) &&
           !flags.testAny(CapabilityFlag::PasswordOrSensitive) &&
           !flags.test(CapabilityFlag::Disable);
}

class Candidate final : public CandidateWord {
public:
    Candidate(std::string label, std::function<void(InputContext *)> select)
        : CandidateWord(Text(std::move(label))), select_(std::move(select)) {}

    void select(InputContext *context) const override {
        // Selecting a candidate may replace the panel and destroy this list.
        const auto callback = select_;
        callback(context);
    }

private:
    std::function<void(InputContext *)> select_;
};

class Kizkey final : public AddonInstance {
public:
    explicit Kizkey(Instance &instance) {
        // Hazkey can filter a shortcut before PostInputMethod sees it.
        handlers_.push_back(instance.watchEvent<EventType::InputContextKeyEvent>(
            EventWatcherPhase::PreInputMethod, [this](KeyEvent &event) {
                open(event);
                if (!event.filtered()) {
                    select(event);
                }
            }));
        handlers_.push_back(instance.watchEvent<EventType::InputContextSurroundingTextUpdated>(
            EventWatcherPhase::PreInputMethod, [this](SurroundingTextUpdatedEvent &event) {
                auto *context = event.inputContext();
                // Wayland frontends can resend the same state for each key event.
                if (context_.get() == context && !sameSurrounding(context->surroundingText())) {
                    close(context);
                }
            }));
        for (const auto type : {EventType::InputContextFocusOut,
                                EventType::InputContextReset,
                                EventType::InputContextCapabilityChanged,
                                EventType::InputContextInputMethodDeactivated}) {
            handlers_.push_back(instance.watchEvent(
                type, EventWatcherPhase::PreInputMethod, [this](Event &event) {
                    close(static_cast<InputContextEvent &>(event).inputContext());
                }));
        }
    }

    ~Kizkey() override { close(context_.get(), false); }

private:
    void open(KeyEvent &event) {
        if (event.isRelease() || !event.key().check(triggerKey) ||
            event.rawKey().states().test(KeyState::Repeat)) {
            return;
        }

        auto *context = event.inputContext();
        if (!canComplete(*context) || !context->inputPanel().empty()) {
            return;
        }

        const auto &surrounding = context->surroundingText();
        if (!surrounding.isValid() || surrounding.cursor() != surrounding.anchor()) {
            return;
        }

        const auto cursor = surrounding.cursor();
        const auto start = cursor - std::min(cursor, 256U);
        const auto &text = surrounding.text();
        const auto prefix = std::string(utf8::nextNChar(text.begin(), start),
                                        utf8::nextNChar(text.begin(), cursor));
        auto matches = completion_.find(prefix);
        if (matches.empty()) {
            return;
        }

        close(context_.get());
        surrounding_ = surrounding;
        auto profiles = std::make_unique<CommonCandidateList>();
        const auto generation = generation_ + 1;
        for (auto &match : matches) {
            auto label = match.name;
            profiles->append<Candidate>(std::move(label),
                [this, generation, match = std::move(match)](InputContext *input) {
                    if (isCurrent(input, generation)) {
                        showSuggestions(input, match.suggestions);
                    }
                });
        }
        show(context, std::move(profiles));
        event.filterAndAccept();
    }

    void showSuggestions(InputContext *context, const std::vector<Suggestion> &suggestions) {
        auto candidates = std::make_unique<CommonCandidateList>();
        const auto generation = generation_ + 1;
        for (const auto &suggestion : suggestions) {
            candidates->append<Candidate>(suggestion.phrase,
                [this, generation, suffix = suggestion.suffix](InputContext *input) {
                    if (isCurrent(input, generation)) {
                        close(input);
                        input->commitString(suffix);
                    }
                });
        }
        show(context, std::move(candidates));
    }

    void show(InputContext *context, std::unique_ptr<CommonCandidateList> candidates) {
        candidates->setSelectionKey(selectionKeys);
        candidates->setPageSize(selectionKeys.size());
        candidates->setGlobalCursorIndex(0);
        context->inputPanel().setCandidateList(std::move(candidates));
        candidateList_ = context->inputPanel().candidateList();
        context_ = context->watch();
        ++generation_;
        context->updateUserInterface(UserInterfaceComponent::InputPanel);
    }

    bool sameSurrounding(const SurroundingText &surrounding) const {
        return surrounding.isValid() && surrounding.cursor() == surrounding_.cursor() &&
               surrounding.anchor() == surrounding_.anchor() &&
               surrounding.text() == surrounding_.text();
    }

    bool isCurrent(InputContext *context, std::size_t generation) const {
        const auto list = candidateList_.lock();
        return generation == generation_ && context_.get() == context && list &&
               context->inputPanel().candidateList() == list && canComplete(*context) &&
               sameSurrounding(context->surroundingText());
    }

    void close(InputContext *context, bool update = true) {
        if (!context || context_.get() != context) {
            return;
        }

        const auto list = candidateList_.lock();
        context_.unwatch();
        candidateList_.reset();
        surrounding_ = SurroundingText();
        ++generation_;
        if (list && context->inputPanel().candidateList() == list) {
            context->inputPanel().setCandidateList(nullptr);
            if (update) {
                context->updateUserInterface(UserInterfaceComponent::InputPanel);
            }
        }
    }

    void select(KeyEvent &event) {
        auto *context = event.inputContext();
        if (event.isRelease() || !isCurrent(context, generation_)) {
            return;
        }

        const auto list = std::static_pointer_cast<CommonCandidateList>(candidateList_.lock());
        const auto key = event.key();
        auto index = key.keyListIndex(selectionKeys);
        if (key.check(Key("Return"))) {
            index = list->cursorIndex();
        }

        if (index >= 0 && index < list->size()) {
            if (!event.rawKey().states().test(KeyState::Repeat)) {
                list->candidate(index).select(context);
            }
        } else if (key.check(Key("Down"))) {
            list->nextCandidate();
            context->updateUserInterface(UserInterfaceComponent::InputPanel);
        } else if (key.check(Key("Up"))) {
            list->prevCandidate();
            context->updateUserInterface(UserInterfaceComponent::InputPanel);
        } else if (key.check(triggerKey) && event.rawKey().states().test(KeyState::Repeat)) {
            event.filterAndAccept();
            return;
        } else if (key.check(Key("Escape")) || key.check(triggerKey)) {
            close(context);
        } else {
            if (!key.isModifier()) {
                close(context);
            }
            return;
        }
        event.filterAndAccept();
    }

    Completion completion_;
    TrackableObjectReference<InputContext> context_;
    std::weak_ptr<CandidateList> candidateList_;
    SurroundingText surrounding_;
    std::size_t generation_ = 0;
    std::vector<std::unique_ptr<HandlerTableEntry<EventHandler>>> handlers_;
};

class KizkeyFactory final : public AddonFactory {
    AddonInstance *create(AddonManager *manager) override {
        return new Kizkey(*manager->instance());
    }
};
} // namespace

FCITX_ADDON_FACTORY(KizkeyFactory)
