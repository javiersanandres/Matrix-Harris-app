#pragma once

namespace ui::style {

    // Rings the button the keyboard is on, in every window of the application:
    // the buttons' style sheets leave out the system's mark, so moving with Tab
    // showed nothing. Only for a focus that came from the keyboard; the mouse
    // and a dialog's first focus show none. Calling it again does nothing.
    void ringKeyboardFocus();

} // namespace ui::style
