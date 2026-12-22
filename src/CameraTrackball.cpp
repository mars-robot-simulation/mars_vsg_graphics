#include "CameraTrackball.hpp"

namespace mars
{
    namespace vsg_graphics
    {
        CameraTrackball::CameraTrackball(vsg::ref_ptr<vsg::Camera> camera,
                                         vsg::ref_ptr<vsg::EllipsoidModel> ellipsoidModel) :
            Inherit(camera, ellipsoidModel)
        {
        }

        bool CameraTrackball::isShiftKey(vsg::KeySymbol key)
        {
            return key == vsg::KEY_Shift_L || key == vsg::KEY_Shift_R;
        }

        vsg::ButtonMask CameraTrackball::toPanMask(vsg::ButtonMask mask) const
        {
            return static_cast<vsg::ButtonMask>((mask & ~shiftPanButtonMask) | panButtonMask);
        }

        void CameraTrackball::apply(vsg::KeyPressEvent& keyPress)
        {
            // track the state independent of handled flags and focus of the trackball
            if (isShiftKey(keyPress.keyBase))
            {
                shiftPressed = true;
            }
            else
            {
                // any other key reports the current modifier state
                shiftPressed = (keyPress.keyModifier & vsg::MODKEY_Shift) != 0;
            }
            vsg::Trackball::apply(keyPress);
        }

        void CameraTrackball::apply(vsg::KeyReleaseEvent& keyRelease)
        {
            // Note: on the release of the Shift key itself the modifier may still be
            // reported as set (e.g. vsgQt adds MODKEY_Shift for Qt::Key_Shift),
            // therefore the key symbol decides.
            if (isShiftKey(keyRelease.keyBase))
            {
                shiftPressed = false;
            }
            else
            {
                shiftPressed = (keyRelease.keyModifier & vsg::MODKEY_Shift) != 0;
            }
            vsg::Trackball::apply(keyRelease);
        }

        void CameraTrackball::apply(vsg::FocusOutEvent& focusOut)
        {
            // the release of Shift is not reported while the window has no focus
            shiftPressed = false;
            vsg::Trackball::apply(focusOut);
        }

        void CameraTrackball::apply(vsg::ButtonPressEvent& buttonPress)
        {
            if (buttonPress.mask & shiftPanButtonMask)
            {
                shiftPanActive = shiftPressed;
            }

            if (shiftPanActive)
            {
                // the event is shared with other handlers, so restore the original mask
                const auto mask = buttonPress.mask;
                buttonPress.mask = toPanMask(mask);
                vsg::Trackball::apply(buttonPress);
                buttonPress.mask = mask;
            }
            else
            {
                vsg::Trackball::apply(buttonPress);
            }
        }

        void CameraTrackball::apply(vsg::ButtonReleaseEvent& buttonRelease)
        {
            // releasing the left button (button 1) ends the shift pan,
            // releasing Shift during the drag does not
            if (buttonRelease.button == 1 || (buttonRelease.mask & shiftPanButtonMask) == 0)
            {
                shiftPanActive = false;
            }
            vsg::Trackball::apply(buttonRelease);
        }

        void CameraTrackball::apply(vsg::MoveEvent& moveEvent)
        {
            if (shiftPanActive && (moveEvent.mask & shiftPanButtonMask))
            {
                const auto mask = moveEvent.mask;
                moveEvent.mask = toPanMask(mask);
                vsg::Trackball::apply(moveEvent);
                moveEvent.mask = mask;
            }
            else
            {
                vsg::Trackball::apply(moveEvent);
            }
        }
    }
}
