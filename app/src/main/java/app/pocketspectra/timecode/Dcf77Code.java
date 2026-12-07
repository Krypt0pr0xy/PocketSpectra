// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.timecode;

import java.time.DateTimeException;
import java.time.LocalDate;
import java.time.LocalDateTime;
import java.time.ZoneOffset;

/**
 * The DCF77 time code: one minute of second marks (bits) to a date and time, and the rule when a
 * decoded minute counts as confirmed. Pulse detection is in {@link Dcf77Decoder}; another time
 * transmitter (MSF, WWVB, ...) would need its own code class and pulse widths.
 *
 * <p>Layout as PTB describes it ("DCF77 time code", ptb.de, read 2026-11-30): second mark 0 is
 * always 0; 1-14 carry third-party warnings and weather data (not decoded here); 15 call bit;
 * 16 A1 (CET/CEST change announced for the hour before it); 17-18 Z1/Z2 (CEST: Z1 = 1, CET: Z2 = 1);
 * 19 A2 (leap second announced for the hour before it); 20 start of time, always 1; then minute,
 * hour, day, weekday (ISO 8601, Monday = 1), month and year (two digits) in BCD with even parity
 * bits P1 (minute), P2 (hour) and P3 (the 22 date bits). The code describes the FOLLOWING minute.
 * Bit positions and BCD weights cross-checked with the time code table in Wikipedia's "DCF77" and
 * the sigrok DCF77 protocol decoder page (minute 21-27 + P1 28, hour 29-34 + P2 35, day 36-41,
 * weekday 42-44, month 45-49, year 50-57, P3 58). A leap second: second mark 59 is sent as a 0
 * (0.1 s) and the inserted 60th second has no reduction, so that minute has 60 bits.
 */
public final class Dcf77Code {
    /** Symbols of one second as the decoder classifies it. */
    public static final byte ZERO = 0, ONE = 1, UNCLEAR = 2, MARK = 3;  // MARK: no reduction

    private Dcf77Code() {}

    /** A decoded minute: the time that begins with the next minute marker. */
    public static final class Minute {
        public final int year, month, day, weekday, hour, minute;
        public final boolean cest, announceZone, announceLeap, callBit, leapSecond;

        Minute(int year, int month, int day, int weekday, int hour, int minute,
               boolean cest, boolean announceZone, boolean announceLeap, boolean callBit, boolean leapSecond) {
            this.year = year; this.month = month; this.day = day; this.weekday = weekday;
            this.hour = hour; this.minute = minute; this.cest = cest; this.announceZone = announceZone;
            this.announceLeap = announceLeap; this.callBit = callBit; this.leapSecond = leapSecond;
        }

        /** Start of this minute in UTC milliseconds (CET = UTC+1, CEST = UTC+2). */
        public long utcMillis() {
            return LocalDateTime.of(year, month, day, hour, minute).toEpochSecond(ZoneOffset.ofHours(cest ? 2 : 1)) * 1000L;
        }

        @Override public String toString() {
            return String.format(java.util.Locale.ROOT, "%04d-%02d-%02d %02d:%02d %s wd%d%s%s%s%s",
                year, month, day, hour, minute, cest ? "CEST" : "CET", weekday,
                announceZone ? " A1" : "", announceLeap ? " A2" : "", callBit ? " R" : "", leapSecond ? " leap" : "");
        }
    }

    private static int bcd(byte[] s, int from, int n) {
        final int[] w = {1, 2, 4, 8, 10, 20, 40, 80};
        int v = 0;
        for (int i = 0; i < n; i++) v += s[from + i] * w[i];
        return v;
    }

    private static boolean evenParity(byte[] s, int from, int to) {  // inclusive, parity bit included
        int ones = 0;
        for (int i = from; i <= to; i++) ones += s[i];
        return (ones & 1) == 0;
    }

    /**
     * Decodes the second marks 0 .. len-1 of one minute (len 59, or 60 in a minute with a leap
     * second). Returns null unless every check passes: all bits from 15 on clear (0 or 1), the
     * fixed bits, one time zone, the three parities, BCD digits in range, a real date whose
     * weekday matches. Bits 1-14 are not looked at.
     */
    public static Minute decode(byte[] s, int len) {
        if (len != 59 && len != 60) return null;
        if (s[0] != ZERO) return null;
        for (int i = 15; i < len; i++) if (s[i] != ZERO && s[i] != ONE) return null;
        if (s[20] != ONE || s[17] == s[18]) return null;
        if (!evenParity(s, 21, 28) || !evenParity(s, 29, 35) || !evenParity(s, 36, 58)) return null;
        final boolean leap = len == 60;
        if (leap && (s[19] != ONE || s[59] != ZERO)) return null;  // only announced, with mark 59 sent as 0
        int mu = bcd(s, 21, 4), hu = bcd(s, 29, 4), du = bcd(s, 36, 4), mou = bcd(s, 45, 4), yu = bcd(s, 50, 4), yt = bcd(s, 54, 4);
        if (mu > 9 || hu > 9 || du > 9 || mou > 9 || yu > 9 || yt > 9) return null;
        int minute = mu + 10 * bcd(s, 25, 3);
        int hour = hu + 10 * bcd(s, 33, 2);
        int day = du + 10 * bcd(s, 40, 2);
        int weekday = bcd(s, 42, 3);
        int month = mou + 10 * s[49];
        int year = 2000 + yu + 10 * yt;  // the code has two digits; this receiver assumes 2000-2099
        if (minute > 59 || hour > 23 || weekday < 1) return null;
        if (leap && minute != 0) return null;  // leap seconds come at the end of an hour (PTB)
        try {
            if (LocalDate.of(year, month, day).getDayOfWeek().getValue() != weekday) return null;
        } catch (DateTimeException e) {
            return null;
        }
        return new Minute(year, month, day, weekday, hour, minute, s[17] == ONE, s[16] == ONE, s[19] == ONE, s[15] == ONE, leap);
    }

    /**
     * Confirmation rule: a decoded minute is confirmed when the minute received directly before it
     * (no second missing between the two markers) decoded too and names exactly one minute
     * earlier (compared in UTC, so the CET/CEST change counts as one minute).
     */
    public static final class Chain {
        private Minute last;
        private long lastMarker;
        private int run;

        /** A minute decoded at the marker counted as clock second [marker], after [len] second marks. */
        public boolean add(Minute m, long marker, int len) {
            boolean ok = last != null && marker - lastMarker == len + 1 && m.utcMillis() - last.utcMillis() == 60_000L;
            run = ok ? run + 1 : 1;
            last = m;
            lastMarker = marker;
            return ok;
        }

        /** Minutes in a row that decoded and followed each other (1 after a single minute). */
        public int run() { return last == null ? 0 : run; }

        /** A minute that did not decode, or a break in the second clock. */
        public void fail() { last = null; run = 0; }
    }

    /** Minutes in a row needed to replace a running confirmed time that disagrees. */
    public static final int REPLACE_RUN = 3;

    /**
     * Whether a newly confirmed minute [m] (at clock second [sec], [run] minutes in a row) is
     * taken. While a confirmed time [running] (confirmed at second [runningSec]) is shown, a
     * pair of minutes with the same two bit errors could pass every check and set a wrong time
     * (an hour off with Z1/Z2 swapped, ten minutes off in the minute tens). A minute that agrees
     * with the running time is taken; one that disagrees only after [REPLACE_RUN] in a row.
     */
    public static boolean accept(Minute running, long runningSec, Minute m, long sec, int run) {
        if (running == null) return true;
        long minutes = Math.round((sec - runningSec) / 60.0);
        if (m.utcMillis() == running.utcMillis() + minutes * 60_000L) return true;
        return run >= REPLACE_RUN;
    }
}
