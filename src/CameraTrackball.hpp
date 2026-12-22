#pragma once

#include <vsg/all.h>

namespace mars
{
    namespace vsg_graphics
    {
        /**
         * vsg::Trackball with an additional modifier binding:
         * Shift + left mouse button pans the camera in the camera frame
         * (x: camera side vector, y: camera up vector), identical to the
         * middle mouse button of vsg::Trackball.
         *
         * Uses VSG events only (no window toolkit dependency): vsg::ButtonPressEvent
         * carries no keyboard modifiers, so the state of the Shift key is tracked from
         * the KeyPressEvent/KeyReleaseEvent of the window. Key events only arrive while
         * the window has the keyboard focus, i.e. Shift has to be pressed (again)
         * after the window got the focus.
         */
        class CameraTrackball : public vsg::Inherit<vsg::Trackball, CameraTrackball>
        {
        public:
            explicit CameraTrackball(vsg::ref_ptr<vsg::Camera> camera,
                                     vsg::ref_ptr<vsg::EllipsoidModel> ellipsoidModel = {});

            // button that pans the camera while Shift is pressed
            vsg::ButtonMask shiftPanButtonMask = vsg::BUTTON_MASK_1;

            // keep the other apply() overloads of vsg::Trackball visible
            using vsg::Trackball::apply;

            void apply(vsg::KeyPressEvent& keyPress) override;
            void apply(vsg::KeyReleaseEvent& keyRelease) override;
            void apply(vsg::FocusOutEvent& focusOut) override;
            void apply(vsg::ButtonPressEvent& buttonPress) override;
            void apply(vsg::ButtonReleaseEvent& buttonRelease) override;
            void apply(vsg::MoveEvent& moveEvent) override;

        protected:
            // current state of the Shift key, tracked from key events
            bool shiftPressed = false;
            // true from a Shift + button press until the button is released
            bool shiftPanActive = false;

            static bool isShiftKey(vsg::KeySymbol key);

            // replaces the shift pan button by the pan button of vsg::Trackball
            vsg::ButtonMask toPanMask(vsg::ButtonMask mask) const;
        };
    }
}

EVSG_type_name(mars::vsg_graphics::CameraTrackball);
