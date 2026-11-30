#include "Overlays.h"

#include "ui/theme/Theme.h"

#include <algorithm>

namespace vc::ui {

juce::Component* findOverlayRoot (juce::Component* from)
{
    for (auto* c = from; c != nullptr; c = c->getParentComponent())
        if (dynamic_cast<OverlayRoot*> (c) != nullptr)
            return c;
    return from != nullptr ? from->getTopLevelComponent() : nullptr;
}

//==============================================================================
class DialogHost::Frame final : public juce::Component
{
public:
    Frame (DialogHost& h, juce::String t, std::unique_ptr<juce::Component> c, std::vector<DialogHost::Button> b)
        : host (h), title (std::move (t)), content (std::move (c)), buttonSpecs (std::move (b))
    {
        addAndMakeVisible (*content);
        closeButton.onClick = [this] { host.close(); };
        addAndMakeVisible (closeButton);
        for (size_t i = 0; i < buttonSpecs.size(); ++i)
        {
            auto* btn = buttons.add (new PushButton (buttonSpecs[i].text, buttonSpecs[i].kind));
            btn->onClick = [this, i]
            {
                auto action = buttonSpecs[i].action;
                juce::Component::SafePointer<DialogHost> safeHost (&host);
                const auto* self = this;
                if (action)
                    action();
                // Close only this dialog: the action may have opened another one.
                if (safeHost != nullptr && safeHost->frame.get() == self)
                    safeHost->close();
            };
            addAndMakeVisible (btn);
        }
    }

    juce::Rectangle<int> preferredSize() const
    {
        const int w = juce::jmax (360, content->getWidth() + 2 * metrics().space5);
        const int h = content->getHeight() + 56 + (buttons.isEmpty() ? metrics().space5 : 72);
        return { w, h };
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::get();
        auto r = getLocalBounds().toFloat();
        for (int i = 0; i < 6; ++i)
        {
            g.setColour (col (Role::shadow).withMultipliedAlpha (0.2f));
            g.fillRoundedRectangle (r.expanded ((float) i * 2.0f).translated (0.0f, 4.0f), t.m().radiusCard + (float) i * 2.0f);
        }
        g.setColour (col (Role::panel));
        g.fillRoundedRectangle (r, t.m().radiusCard);
        g.setColour (col (Role::divider));
        g.drawRoundedRectangle (r.reduced (0.5f), t.m().radiusCard, t.m().divider);

        g.setColour (col (Role::text));
        g.setFont (t.title());
        g.drawText (title, getLocalBounds().reduced (metrics().space5, 0).withHeight (56), juce::Justification::centredLeft);
        if (! buttons.isEmpty())
        {
            g.setColour (col (Role::divider));
            g.fillRect (0, getHeight() - 64, getWidth(), 1);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto top = r.removeFromTop (56);
        closeButton.setBounds (top.removeFromRight (52).withSizeKeepingCentre (30, 30));
        if (! buttons.isEmpty())
        {
            auto bar = r.removeFromBottom (64).reduced (metrics().space5, 16);
            for (int i = buttons.size(); --i >= 0;)
            {
                auto* b = buttons[i];
                b->setBounds (bar.removeFromRight (juce::jmax (96, b->getIdealWidth())));
                bar.removeFromRight (metrics().space2);
            }
        }
        content->setBounds (r.reduced (metrics().space5, 0).withTrimmedBottom (buttons.isEmpty() ? metrics().space5 : 0));
    }

    DialogHost& host;
    juce::String title;
    std::unique_ptr<juce::Component> content;
    std::vector<DialogHost::Button> buttonSpecs;
    juce::OwnedArray<PushButton> buttons;
    IconButton closeButton { Icon::close, "Close" };
};

DialogHost::DialogHost()
{
    setVisible (false);
    setWantsKeyboardFocus (true);
}

DialogHost::~DialogHost()
{
    frame = nullptr;
    retired.clear();
}

void DialogHost::retireFrame()
{
    if (frame == nullptr)
        return;
    frame->setVisible (false);
    retired.push_back (std::move (frame));
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<DialogHost> (this)]
    {
        if (safe != nullptr)
            safe->retired.clear();
    });
}

void DialogHost::show (juce::String title, std::unique_ptr<juce::Component> content, std::vector<Button> buttons,
                       bool dismissable)
{
    retireFrame();
    frame = std::make_unique<Frame> (*this, std::move (title), std::move (content), std::move (buttons));
    canDismiss = dismissable;
    addAndMakeVisible (*frame);
    setVisible (true);
    toFront (true);
    resized();
    if (isShowing())
        grabKeyboardFocus();
}

void DialogHost::close()
{
    // Defer deletion: close() is often called from inside the frame's own callbacks.
    retireFrame();
    setVisible (false);
}

void DialogHost::confirm (juce::String title, juce::String msg, juce::String okText, std::function<void()> onOk,
                          bool destructive)
{
    auto label = std::make_unique<TextLabel> (msg, TextLabel::Style::secondary);
    label->setJustification (juce::Justification::topLeft);
    label->setSize (metrics().dialogMinWidth + metrics().space6 * 2 - metrics().space1 * 3, metrics().dialogFooterHeight);
    show (std::move (title), std::move (label),
          { { "Cancel", PushButton::Kind::neutral, {} },
            { okText, destructive ? PushButton::Kind::danger : PushButton::Kind::primary, std::move (onOk) } });
}

void DialogHost::prompt (juce::String title, juce::String labelText, juce::String initial, juce::String okText,
                         std::function<void (const juce::String&)> onOk, int maxLength)
{
    class Prompt final : public juce::Component
    {
    public:
        Prompt (juce::String l, const juce::String& initialText, int maxLen) : label (std::move (l), TextLabel::Style::secondary)
        {
            const auto& m = metrics();
            styleTextField (editor);
            editor.setInputRestrictions (maxLen);
            editor.setText (initialText, false);
            editor.setTitle (label.getText());
            editor.setSelectAllWhenFocused (true);
            addAndMakeVisible (label);
            addAndMakeVisible (editor);
            setSize (m.dialogMinWidth, m.captionHeight + m.space1 + m.inputHeight);
        }
        void resized() override
        {
            auto r = getLocalBounds();
            label.setBounds (r.removeFromTop (metrics().captionHeight));
            editor.setBounds (r.removeFromBottom (metrics().inputHeight));
        }
        void visibilityChanged() override { focusSoon(); }
        void parentHierarchyChanged() override { focusSoon(); }
        void focusSoon()
        {
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<Prompt> (this)]
            {
                if (safe != nullptr && safe->editor.isShowing())
                    safe->editor.grabKeyboardFocus();
            });
        }
        TextLabel label;
        juce::TextEditor editor;
    };
    auto content = std::make_unique<Prompt> (std::move (labelText), initial, maxLength);
    auto* p = content.get();
    auto ok = std::make_shared<std::function<void (const juce::String&)>> (std::move (onOk));
    p->editor.onReturnKey = [this, p, ok]
    {
        const auto t = p->editor.getText().trim();
        if (t.isEmpty())
            return;
        auto cb = *ok;
        close();   // destroys p
        if (cb)
            cb (t);
    };
    show (std::move (title), std::move (content),
          { { "Cancel", PushButton::Kind::neutral, {} },
            { okText, PushButton::Kind::primary, [p, ok]
              {
                  const auto t = p->editor.getText().trim();
                  if (t.isNotEmpty() && *ok)
                      (*ok) (t);
              } } });
}

void DialogHost::message (juce::String title, juce::String msg)
{
    auto label = std::make_unique<TextLabel> (msg, TextLabel::Style::secondary);
    label->setJustification (juce::Justification::topLeft);
    const int lines = juce::jmax (2, juce::StringArray::fromLines (msg).size() + msg.length() / 90);
    label->setSize (metrics().settingsWidth * 3 / 4, juce::jmin (metrics().dialogMinWidth, lines * juce::roundToInt (metrics().fontBody * 1.4f)));
    show (std::move (title), std::move (label), { { "OK", PushButton::Kind::primary, {} } });
}

void DialogHost::paint (juce::Graphics& g)
{
    g.fillAll (col (Role::scrim));
}

void DialogHost::resized()
{
    if (frame != nullptr)
    {
        auto size = frame->preferredSize();
        size.setWidth (juce::jmin (size.getWidth(), getWidth() - 40));
        size.setHeight (juce::jmin (size.getHeight(), getHeight() - 40));
        frame->setBounds (size.withCentre (getLocalBounds().getCentre()));
    }
}

void DialogHost::mouseDown (const juce::MouseEvent& e)
{
    if (canDismiss && frame != nullptr && ! frame->getBounds().contains (e.getPosition()))
        close();
}

bool DialogHost::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::escapeKey && canDismiss)
    {
        close();
        return true;
    }
    return false;
}

//==============================================================================
ToastHost::ToastHost()
{
    setInterceptsMouseClicks (false, false);
}

void ToastHost::show (juce::String text, Kind kind, int millis)
{
    toasts.push_back ({ std::move (text), kind, juce::Time::getMillisecondCounterHiRes() + millis, 0.0f });
    if (toasts.size() > 4)
        toasts.erase (toasts.begin());
    startTimerHz (30);
    repaint();
}

void ToastHost::timerCallback()
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    for (auto& t : toasts)
        t.alpha = now < t.expiresAt ? juce::jmin (1.0f, t.alpha + 0.2f) : t.alpha - 0.1f;
    toasts.erase (std::remove_if (toasts.begin(), toasts.end(), [] (const Toast& t) { return t.alpha <= 0.0f; }),
                  toasts.end());
    if (toasts.empty())
        stopTimer();
    repaint();
}

void ToastHost::paint (juce::Graphics& g)
{
    const auto& th = Theme::get();
    int y = getHeight() - 16;
    for (auto it = toasts.rbegin(); it != toasts.rend(); ++it)
    {
        const auto& t = *it;
        juce::GlyphArrangement ga;
        ga.addLineOfText (th.body(), t.text, 0.0f, 0.0f);
        const int w = juce::jmin (getWidth() - 40, (int) ga.getBoundingBox (0, -1, true).getWidth() + 64);
        const int h = 40;
        y -= h;
        auto r = juce::Rectangle<int> (w, h).withCentre ({ getWidth() / 2, y + h / 2 }).toFloat();
        y -= 8;

        const Role accentRole = t.kind == Kind::success ? Role::success
                              : t.kind == Kind::warning ? Role::warning
                              : t.kind == Kind::error ? Role::danger : Role::accent;
        juce::Graphics::ScopedSaveState s (g);
        g.setOpacity (t.alpha);
        g.setColour (col (Role::shadow));
        g.fillRoundedRectangle (r.translated (0.0f, 3.0f), th.m().radiusCard);
        g.setColour (col (Role::raised));
        g.fillRoundedRectangle (r, th.m().radiusCard);
        g.setColour (col (Role::divider));
        g.drawRoundedRectangle (r.reduced (0.5f), th.m().radiusCard, 1.0f);
        auto content = r.reduced (14.0f, 0.0f);
        const Icon icon = t.kind == Kind::success ? Icon::check : t.kind == Kind::info ? Icon::info : Icon::warning;
        drawIcon (g, icon, content.removeFromLeft (18.0f).withSizeKeepingCentre (18.0f, 18.0f), col (accentRole));
        content.removeFromLeft (10.0f);
        g.setColour (col (Role::text));
        g.setFont (th.body());
        g.drawFittedText (t.text, content.toNearestInt(), juce::Justification::centredLeft, 1, 1.0f);
    }
}

//==============================================================================
class Dropdown::Popup final : public juce::Component,
                              private juce::ListBoxModel,
                              private juce::TextEditor::Listener
{
public:
    Popup (Dropdown& d, juce::Rectangle<int> anchor) : owner (d)
    {
        list.setModel (this);
        list.setRowHeight (30);
        list.setOutlineThickness (0);
        list.getViewport()->setScrollBarThickness (10);
        addAndMakeVisible (list);
        search.setTextToShowWhenEmpty ("Search...", col (Role::textSecondary));
        search.setFont (Theme::get().body());
        search.setIndents (30, 7);
        search.addListener (this);
        search.setVisible (owner.searchable && owner.items.size() > 6);
        addChildComponent (search);
        anchorArea = anchor;
        setWantsKeyboardFocus (true);
        refilter();
    }

    /** The owner's items changed while open: rebuild the filtered rows. */
    void itemsChanged() { refilter(); }

    void parentHierarchyChanged() override
    {
        if (! isShowing())
            return;
        if (search.isVisible())
            search.grabKeyboardFocus();
        else
            grabKeyboardFocus();
    }

    juce::Rectangle<int> panelBounds() const
    {
        const int rows = juce::jlimit (1, 10, (int) filtered.size());
        const int h = rows * 30 + 10 + (search.isVisible() ? 42 : 0);
        const int w = juce::jmax (anchorArea.getWidth(), 220);
        juce::Rectangle<int> r (anchorArea.getX(), anchorArea.getBottom() + 4, w, h);
        if (r.getBottom() > getHeight() - 8)
            r.setY (anchorArea.getY() - h - 4);
        return r.constrainedWithin (getLocalBounds().reduced (8));
    }

    void resized() override
    {
        auto r = panelBounds().reduced (5);
        if (search.isVisible())
        {
            search.setBounds (r.removeFromTop (34));
            r.removeFromTop (8);
        }
        list.setBounds (r);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::get();
        auto r = panelBounds().toFloat();
        g.setColour (col (Role::shadow));
        g.fillRoundedRectangle (r.translated (0.0f, 3.0f).expanded (1.0f), t.m().radiusCard);
        g.setColour (col (Role::raised));
        g.fillRoundedRectangle (r, t.m().radiusCard);
        g.setColour (col (Role::divider));
        g.drawRoundedRectangle (r.reduced (0.5f), t.m().radiusCard, 1.0f);
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        if (search.isVisible())
            drawIcon (g, Icon::search, search.getBounds().toFloat().removeFromLeft (30.0f).reduced (8.0f),
                      col (Role::textSecondary));
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! panelBounds().contains (e.getPosition()))
            dismiss();
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k == juce::KeyPress::escapeKey) { dismiss(); return true; }
        if (k == juce::KeyPress::downKey) { move (1); return true; }
        if (k == juce::KeyPress::upKey) { move (-1); return true; }
        if (k == juce::KeyPress::returnKey) { choose (list.getSelectedRow()); return true; }
        return false;
    }

private:
    int getNumRows() override { return (int) filtered.size(); }

    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, (int) filtered.size()))
            return;
        const auto& item = owner.items[(size_t) filtered[(size_t) row]];
        const auto& t = Theme::get();
        auto r = juce::Rectangle<int> (0, 0, w, h).reduced (2, 1);
        if (selected && item.enabled)
        {
            g.setColour (col (Role::hover));
            g.fillRoundedRectangle (r.toFloat(), t.m().radiusControl);
        }
        const bool isCurrent = item.id == owner.selectedId;
        auto left = r.removeFromLeft (24);
        if (isCurrent)
            drawIcon (g, Icon::check, left.toFloat().reduced (5.0f), col (Role::accent));
        if (item.detail.isNotEmpty())
        {
            g.setColour (col (Role::textSecondary));
            g.setFont (t.small());
            g.drawText (item.detail, r.removeFromRight (120).reduced (6, 0), juce::Justification::centredRight);
        }
        g.setColour (item.enabled ? col (Role::text) : col (Role::textDisabled));
        g.setFont (t.body (isCurrent));
        g.drawFittedText (item.text, r, juce::Justification::centredLeft, 1, 1.0f);
    }

    void listBoxItemClicked (int row, const juce::MouseEvent&) override { choose (row); }
    void returnKeyPressed (int row) override { choose (row); }

    void textEditorTextChanged (juce::TextEditor&) override { refilter(); }
    void textEditorReturnKeyPressed (juce::TextEditor&) override { choose (list.getSelectedRow()); }
    void textEditorEscapeKeyPressed (juce::TextEditor&) override { dismiss(); }

    void refilter()
    {
        filtered.clear();
        const auto q = search.getText().trim();
        for (size_t i = 0; i < owner.items.size(); ++i)
            if (q.isEmpty() || owner.items[i].text.containsIgnoreCase (q) || owner.items[i].detail.containsIgnoreCase (q))
                filtered.push_back ((int) i);
        list.updateContent();
        int sel = 0;
        for (size_t i = 0; i < filtered.size(); ++i)
            if (owner.items[(size_t) filtered[i]].id == owner.selectedId)
                sel = (int) i;
        list.selectRow (sel);
        resized();
        repaint();
    }

    void move (int delta)
    {
        const int n = (int) filtered.size();
        if (n == 0)
            return;
        list.selectRow (juce::jlimit (0, n - 1, list.getSelectedRow() + delta));
    }

    void choose (int row)
    {
        if (! juce::isPositiveAndBelow (row, (int) filtered.size()))
            return;
        const auto& item = owner.items[(size_t) filtered[(size_t) row]];
        if (! item.enabled)
            return;
        const auto id = item.id;
        juce::Component::SafePointer<Dropdown> safe (&owner);
        dismiss();
        if (safe != nullptr)
            safe->setSelectedId (id, juce::sendNotification);
    }

    void dismiss()
    {
        auto* self = this;
        setVisible (false);
        juce::MessageManager::callAsync ([self] { delete self; });
    }

    Dropdown& owner;
    juce::Rectangle<int> anchorArea;
    juce::ListBox list;
    juce::TextEditor search;
    std::vector<int> filtered;
};

Dropdown::Dropdown()
{
    setWantsKeyboardFocus (true);
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

Dropdown::~Dropdown()
{
    delete popup.getComponent();
}

void Dropdown::setItems (std::vector<DropdownItem> i)
{
    if (i == items)
        return;   // periodic refreshes must not disturb an open popup
    items = std::move (i);
    if (auto* p = dynamic_cast<Popup*> (popup.getComponent()))
        p->itemsChanged();   // keeps row indices valid
    repaint();
}

void Dropdown::setSelectedId (const juce::String& id, juce::NotificationType n)
{
    if (id == selectedId)
        return;
    selectedId = id;
    repaint();
    if (n != juce::dontSendNotification && onChange)
        onChange (selectedId);
}

juce::String Dropdown::getSelectedText() const
{
    for (const auto& i : items)
        if (i.id == selectedId)
            return i.text;
    return {};
}

void Dropdown::paint (juce::Graphics& g)
{
    const auto& t = Theme::get();
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    auto fill = col (Role::raised);
    if (isMouseOver (true) && isEnabled())
        fill = t.hoverOf (fill);
    g.setColour (isEnabled() ? fill : fill.withMultipliedAlpha (0.5f));
    g.fillRoundedRectangle (r, t.m().radiusControl);
    g.setColour (hasKeyboardFocus (false) || popup != nullptr ? col (Role::focus) : col (Role::divider));
    g.drawRoundedRectangle (r, t.m().radiusControl, hasKeyboardFocus (false) ? 1.5f : t.m().divider);

    auto content = r.reduced (10.0f, 0.0f);
    drawIcon (g, Icon::chevronDown, content.removeFromRight (16.0f).withSizeKeepingCentre (16.0f, 16.0f),
              col (Role::textSecondary));
    const auto text = getSelectedText();
    g.setColour (! isEnabled() ? col (Role::textDisabled) : text.isEmpty() ? col (Role::textSecondary) : col (Role::text));
    g.setFont (t.body());
    g.drawFittedText (text.isEmpty() ? placeholder : text, content.toNearestInt().withTrimmedRight (6),
                      juce::Justification::centredLeft, 1, 1.0f);
}

void Dropdown::mouseDown (const juce::MouseEvent&)
{
    if (isEnabled())
        showPopup();
}

bool Dropdown::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::returnKey || k == juce::KeyPress::spaceKey || k == juce::KeyPress::downKey)
    {
        showPopup();
        return true;
    }
    return false;
}

void Dropdown::showPopup()
{
    auto* top = findOverlayRoot (this);
    if (top == nullptr || popup != nullptr)
        return;
    auto anchor = top->getLocalArea (this, getLocalBounds());
    auto* p = new Popup (*this, anchor);
    popup = p;
    p->setBounds (top->getLocalBounds());
    top->addAndMakeVisible (p);
    p->resized();
    repaint();
}

} // namespace vc::ui
