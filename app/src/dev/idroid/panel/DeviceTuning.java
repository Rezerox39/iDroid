// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.view.Display;
import android.view.Window;
import android.view.WindowManager;

import java.util.Locale;

/**
 * What this device is tuned for. The Xiaomi 13 Pro (codename <b>nuwa</b>, Snapdragon 8 Gen 2,
 * Adreno 740) is the reference: its own Qualcomm Vulkan driver is below metal2vulkan's floor,
 * so its frames are drawn through Mesa's Turnip, and its 120 Hz LTPO panel is asked for its
 * fastest mode from the first frame instead of waiting for iOS to report one.
 *
 * <p>The same tuning covers every Adreno 740: Turnip is tried before the device's own driver,
 * and the display's fastest mode at its current resolution is what the app and the GPU host ask
 * for. Other devices keep the upstream order and rates.
 */
final class DeviceTuning {
    /** The Xiaomi 13 Pro's codename, and the models it is sold as. */
    private static final String NUWA = "nuwa";
    private static final String[] NUWA_MODELS = {"2210132c", "2210132g", "2210132i", "2210132j"};

    private DeviceTuning() { }

    static boolean isXiaomi13Pro() {
        String device = lower(Build.DEVICE), product = lower(Build.PRODUCT), model = lower(Build.MODEL);
        if (device.equals(NUWA) || product.equals(NUWA)) return true;
        for (String m : NUWA_MODELS) if (model.equals(m)) return true;
        return isXiaomi() && model.startsWith("2210132");
    }

    static boolean isXiaomi() {
        String maker = lower(Build.MANUFACTURER);
        return maker.contains("xiaomi") || maker.contains("redmi") || maker.contains("poco");
    }

    /**
     * Whether the GPU is an Adreno 740, whose Qualcomm driver lacks shaderInt64 and is refused
     * by metal2vulkan (docs/gpu/adreno-740-turnip.md). The Xiaomi 13 Pro is one; the platform
     * and SoC names cover the other Snapdragon 8 Gen 2 phones.
     */
    static boolean isAdreno740() {
        if (isXiaomi13Pro()) return true;
        String soc = "";
        if (Build.VERSION.SDK_INT >= 31 && Build.SOC_MODEL != null) soc = lower(Build.SOC_MODEL);
        String board = lower(Build.BOARD);
        return soc.contains("sm8550") || soc.contains("8 gen 2") || board.equals("kalama");
    }

    /**
     * The panel's fastest refresh rate at the size the display is in now. Modes of another
     * physical size are left out: a phone may offer 120 Hz only at a lower resolution, and
     * asking iOS for that rate while the panel stays at native/60 makes every frame late or
     * early. With no mode of this size, the fastest of any is the answer.
     */
    static float maxRefreshHz(Context c) {
        DisplayManager dm = c.getSystemService(DisplayManager.class);
        Display d = dm == null ? null : dm.getDisplay(Display.DEFAULT_DISPLAY);
        if (d == null) return 0;
        Display.Mode now = d.getMode();
        float same = 0, any = 0;
        for (Display.Mode m : d.getSupportedModes()) {
            any = Math.max(any, m.getRefreshRate());
            if (now == null || (m.getPhysicalWidth() == now.getPhysicalWidth()
                    && m.getPhysicalHeight() == now.getPhysicalHeight()))
                same = Math.max(same, m.getRefreshRate());
        }
        return same > 0 ? same : any;
    }

    /**
     * Asks the window for the panel's fastest mode at its current size, so that the app's own
     * boot animation and the first frames are not held at 60 Hz until iOS reports a rate.
     * PanelView.onRefreshRate still follows iOS down to a slower mode when it asks for one.
     */
    static void applyMaxRefresh(Window window) {
        if (window == null) return;
        WindowManager wm = window.getWindowManager();
        Display d = wm == null ? null : wm.getDefaultDisplay();
        if (d == null) return;
        Display.Mode now = d.getMode(), best = null;
        for (Display.Mode m : d.getSupportedModes()) {
            if (now != null && (m.getPhysicalWidth() != now.getPhysicalWidth()
                    || m.getPhysicalHeight() != now.getPhysicalHeight()))
                continue;
            if (best == null || m.getRefreshRate() > best.getRefreshRate()) best = m;
        }
        if (best == null) return;
        WindowManager.LayoutParams attrs = window.getAttributes();
        if (attrs.preferredDisplayModeId == best.getModeId()) return;
        attrs.preferredDisplayModeId = best.getModeId();
        attrs.preferredRefreshRate = best.getRefreshRate();  // for a system that ignores the mode id
        window.setAttributes(attrs);
    }

    /**
     * The frame rate the GPU host's window asks the display for: the panel's fastest, as the
     * app asks for it. 0 where it cannot be read (the host keeps its own default).
     */
    static int displayRefreshHz(Context c) {
        float hz = maxRefreshHz(c);
        return hz >= 60 ? Math.round(hz) : 0;
    }

    private static String lower(String s) {
        return s == null ? "" : s.toLowerCase(Locale.ROOT);
    }
}
