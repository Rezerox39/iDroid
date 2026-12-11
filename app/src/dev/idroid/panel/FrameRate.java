// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.content.SharedPreferences;
import android.hardware.display.DisplayManager;
import android.view.Display;
import android.view.Window;
import android.view.WindowManager;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * The rate this app's window asks the panel for, and the cap it may not go over. iOS draws as
 * often as it is told the screen refreshes, and a 120 Hz panel asked for 120 costs battery
 * (and heat, which this phone throttles) for frames a person may not need: a cap holds the
 * window and iOS's own rate at 120, 90 or 60 Hz, and {@link #AUTO} leaves the panel's fastest
 * mode at the size the display is in (DeviceTuning). The cap is kept in preferences, so it
 * holds across boots, and Settings shows it on a phone whose panel can go over 60 Hz.
 *
 * <p>A rate is only ever one of the display's own modes at its current size: asking for one
 * it does not have paces frames late or early (a phone may offer 120 Hz only at a lower
 * resolution, and iOS drawing at 120 while the panel stays at native 60 makes every frame
 * late). A cap without a mode of its own takes the fastest mode under it, or the slowest
 * there is.
 */
final class FrameRate {
    /** The panel's fastest mode at its current size, no cap. */
    static final int AUTO = 0;
    private static final String PREFS = "frame-rate";
    private static final String CAP = "cap";
    private static final String BOOTED = "booted-hz";

    private FrameRate() { }

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    /**
     * The cap the user chose, or {@link #AUTO}. A rate this panel does not have (an older
     * build offered 90 on a 60/120 Hz phone) becomes the fastest mode under it, so a choice
     * always names a rate the screen really runs.
     */
    static int cap(Context c) {
        int hz = prefs(c).getInt(CAP, AUTO);
        if (hz < 60) return AUTO;
        Display d = display(c);
        int panel = 0;
        for (Display.Mode m : modes(d)) panel = Math.max(panel, Math.round(m.getRefreshRate()));
        if (panel <= 0) return hz;  // the display cannot be read: keep what was chosen
        if (hz >= panel) return AUTO;
        for (Display.Mode m : modes(d)) if (Math.round(m.getRefreshRate()) == hz) return hz;
        int under = 0;
        for (Display.Mode m : modes(d)) {
            int r = Math.round(m.getRefreshRate());
            if (r < hz && r > under) under = r;
        }
        return under >= 60 ? under : AUTO;
    }

    static void setCap(Context c, int hz) {
        prefs(c).edit().putInt(CAP, hz >= 60 ? hz : AUTO).apply();
    }

    /**
     * Records the rate this boot actually gave iOS ({@link #hz}), so Settings can say whether
     * the cap it shows is the one the running system started with. iOS takes its draw rate
     * from the environment at start (ikernel --refresh, CA_HEARTBEAT_RATE); a cap chosen while
     * iOS runs cannot change that system's rate, only the screen and the window.
     */
    static void noteBoot(Context c) {
        prefs(c).edit().putInt(BOOTED, hz(c)).apply();
    }

    /** Whether the running iOS began with another rate than the cap asks for now. */
    static boolean restartNeeded(Context c) {
        int booted = prefs(c).getInt(BOOTED, 0), now = hz(c);
        if (now <= 0) return false;
        // No record (a boot from before this was kept): a chosen cap cannot be in that system.
        return booted > 0 ? booted != now : cap(c) != AUTO;
    }

    /**
     * The cap as this display can keep it: iOS's rate is never raised above it, and is held to
     * the rate the panel will really run at under the cap. A cap without a mode of its own
     * snaps to the fastest mode under it, so the window, the GPU host and iOS are told the
     * rate the screen actually has, never one it would have to fake.
     */
    static int clamp(Context c, int hz) {
        int cap = cap(c);
        if (cap == AUTO || hz <= cap) return hz;
        int real = hz(c);
        return real > 0 ? real : cap;
    }

    /**
     * The caps this display can be held to, fastest first: the rates the panel really offers
     * at the size it is in now, under its own fastest (which is {@link #AUTO}). A 60/120 Hz
     * phone offers 60; one with a 90 Hz mode offers 90 and 60. Never a rate the panel does not
     * have: a choice must run at the rate its label names.
     */
    static int[] caps(Context c) {
        Display d = display(c);
        int panel = panelHz(c);
        List<Integer> out = new ArrayList<>();
        if (d != null && panel > 0) {
            for (Display.Mode m : modes(d)) {
                int hz = Math.round(m.getRefreshRate());
                if (hz >= 60 && hz < panel && !out.contains(hz)) out.add(hz);
            }
        }
        out.sort(Collections.reverseOrder());
        int[] caps = new int[out.size()];
        for (int i = 0; i < caps.length; i++) caps[i] = out.get(i);
        return caps;
    }

    /** The panel's fastest rate at the size the display is in, or 0 where it cannot be read. */
    static int panelHz(Context c) {
        Display d = display(c);
        int best = 0;
        if (d != null) for (Display.Mode m : modes(d)) best = Math.max(best, Math.round(m.getRefreshRate()));
        return best;
    }

    /**
     * The rate the display runs at with the cap in place, which is what the window asks for:
     * 0 where the display cannot be read. The GPU's host asks the screen for this one too
     * (Gpu, --refresh), so that its buffer queue is not left paced at 60 Hz.
     */
    static int hz(Context c) {
        Display.Mode m = best(display(c), cap(c));
        return m == null ? 0 : Math.round(m.getRefreshRate());
    }

    /**
     * Puts the window in the mode {@link #hz} names, so that the app's own boot animation and
     * its first frames are at that rate, not at whatever the window had. PanelView.onRefreshRate
     * keeps following iOS under the same cap afterwards.
     */
    static void apply(Window window, Context c) {
        if (window == null) return;
        WindowManager wm = window.getWindowManager();
        Display d = wm == null ? null : wm.getDefaultDisplay();
        Display.Mode best = best(d, cap(c));
        if (best == null) return;
        WindowManager.LayoutParams attrs = window.getAttributes();
        if (attrs.preferredDisplayModeId == best.getModeId()) return;
        attrs.preferredDisplayModeId = best.getModeId();
        attrs.preferredRefreshRate = best.getRefreshRate();  // for a system that ignores the mode id
        window.setAttributes(attrs);
    }

    private static Display display(Context c) {
        DisplayManager dm = c.getSystemService(DisplayManager.class);
        return dm == null ? null : dm.getDisplay(Display.DEFAULT_DISPLAY);
    }

    /** The display's modes at the size it is in now; all of them where it has none of that size. */
    private static List<Display.Mode> modes(Display d) {
        List<Display.Mode> list = new ArrayList<>();
        if (d == null) return list;
        Display.Mode now = d.getMode();
        for (Display.Mode m : d.getSupportedModes()) {
            if (now == null || (m.getPhysicalWidth() == now.getPhysicalWidth()
                    && m.getPhysicalHeight() == now.getPhysicalHeight()))
                list.add(m);
        }
        if (list.isEmpty()) Collections.addAll(list, d.getSupportedModes());
        return list;
    }

    /** The fastest mode at or under the cap; with none, the slowest there is. */
    private static Display.Mode best(Display d, int cap) {
        Display.Mode pick = null;
        for (Display.Mode m : modes(d)) {
            if (cap != AUTO && m.getRefreshRate() > cap + 0.5f) continue;
            if (pick == null || m.getRefreshRate() > pick.getRefreshRate()) pick = m;
        }
        if (pick != null || cap == AUTO) return pick;
        for (Display.Mode m : modes(d))
            if (pick == null || m.getRefreshRate() < pick.getRefreshRate()) pick = m;
        return pick;
    }
}
