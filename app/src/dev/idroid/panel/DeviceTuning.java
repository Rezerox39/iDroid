// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.os.Build;
import android.view.Window;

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
     * Asks the window for the panel's fastest mode at its current size, or the one the frame
     * rate cap allows (FrameRate), so that the app's own boot animation and the first frames
     * are not held at 60 Hz until iOS reports a rate. PanelView.onRefreshRate still follows
     * iOS down to a slower mode when it asks for one, under the same cap.
     */
    static void applyMaxRefresh(Window window) {
        if (window == null) return;
        FrameRate.apply(window, window.getContext());
    }

    /**
     * The frame rate the GPU host's window asks the display for: the panel's fastest at its
     * current size under the frame rate cap (FrameRate). 0 where it cannot be read (the host
     * keeps its own default).
     */
    static int displayRefreshHz(Context c) {
        return FrameRate.hz(c);
    }

    private static String lower(String s) {
        return s == null ? "" : s.toLowerCase(Locale.ROOT);
    }
}
