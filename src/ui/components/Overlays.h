#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "Controls.h"

#include <functional>
#include <memory>
#include <vector>

namespace vc::ui {

/** Marker for the component that hosts popups/overlays (the main content
    component). Popups attach to the nearest OverlayRoot ancestor. */
struct OverlayRoot
{
    virtual ~OverlayRoot() = default;
};

juce::Component* findOverlayRoot (juce::Component* from);

//==============================================================================
/**
    Modal dialog drawn by the app (no native message boxes). The host is a
    transparent child covering the whole window; it dims the background and
    centres a Card with a title, content and buttons. Esc / click outside closes.
*/
class DialogHost final : public juce::Component
{
public:
    struct Button
    {
        juce::String text;
        PushButton::Kind kind = PushButton::Kind::neutral;
        std::function<void()> action;   // called before closing
    };

    DialogHost();
    ~DialogHost() override;

    /** Shows `content` (preferred size = its current size). */
    void show (juce::String title, std::unique_ptr<juce::Component> content, std::vector<Button> buttons = {},
               bool dismissable = true);
    void close();
    bool isOpen() const noexcept { return frame != nullptr; }

    /** Message + OK / Cancel style confirmation. */
    void confirm (juce::String title, juce::String message, juce::String okText, std::function<void()> onOk,
                  bool destructive = false);
    void message (juce::String title, juce::String message);
    /** Single-line text prompt (e.g. a name). `onOk` gets the trimmed text;
        OK is ignored while the text is empty. Enter = OK. */
    void prompt (juce::String title, juce::String label, juce::String initial, juce::String okText,
                 std::function<void (const juce::String&)> onOk, int maxLength = 60);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    class Frame;
    /** Hides the current frame; it's deleted on the next message loop turn
        (close/show are often called from inside the frame's own callbacks). */
    void retireFrame();
    std::unique_ptr<Frame> frame;
    std::vector<std::unique_ptr<Frame>> retired;
    bool canDismiss = true;
};

//==============================================================================
/** Transient notification toasts stacked at the bottom centre. */
class ToastHost final : public juce::Component,
                        private juce::Timer
{
public:
    enum class Kind { info, success, warning, error };

    ToastHost();
    void show (juce::String text, Kind kind = Kind::info, int millis = 3200);
    bool hitTest (int, int) override { return false; }
    void paint (juce::Graphics&) override;

private:
    void timerCallback() override;
    struct Toast
    {
        juce::String text;
        Kind kind;
        double expiresAt;
        float alpha = 0.0f;
    };
    std::vector<Toast> toasts;
};

//==============================================================================
struct DropdownItem
{
    juce::String id, text, section;
    bool enabled = true;
    juce::String detail;   // secondary text on the right

    bool operator== (const DropdownItem&) const = default;
};

/**
    Searchable dropdown: a button showing the current item; clicking opens a
    themed popup with a search field (type to filter, arrows + Enter, Esc).
*/
class Dropdown final : public juce::Component,
                       public juce::SettableTooltipClient
{
public:
    Dropdown();
    ~Dropdown() override;

    void setItems (std::vector<DropdownItem> items);
    const std::vector<DropdownItem>& getItems() const noexcept { return items; }
    void setSelectedId (const juce::String& id, juce::NotificationType n = juce::dontSendNotification);
    const juce::String& getSelectedId() const noexcept { return selectedId; }
    juce::String getSelectedText() const;
    void setPlaceholder (juce::String p) { placeholder = std::move (p); repaint(); }
    void setSearchable (bool s) { searchable = s; }
    std::function<void (const juce::String& id)> onChange;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    bool keyPressed (const juce::KeyPress&) override;

    void showPopup();
    bool isPopupOpen() const noexcept { return popup != nullptr; }

private:
    class Popup;
    std::vector<DropdownItem> items;
    juce::String selectedId, placeholder { "Select..." };
    bool searchable = true;
    juce::Component::SafePointer<juce::Component> popup;
};

} // namespace vc::ui
