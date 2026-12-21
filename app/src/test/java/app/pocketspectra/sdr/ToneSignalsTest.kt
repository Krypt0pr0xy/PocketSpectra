// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.data.Prefs
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File

/**
 * A multimon-ng stand-in: records its arguments and whether it was stopped; [line] plays a line
 * of its output, as the reader thread of ToolProcess would hand it over.
 */
class FakeToneTool : ToolProcess(ApplicationProvider.getApplicationContext(), "multimon") {
    var args: List<String> = emptyList()
    var stopped = false
    var failFifo = false
    /** Runs inside start(), e.g. to hold a start half way. */
    var beforeStart: () -> Unit = {}
    private var out: (String) -> Unit = {}
    private var end: (String?) -> Unit = {}

    override fun makeFifo(name: String): String {
        if (failFifo) throw IllegalStateException("no space")
        return "/cache/$name"
    }

    override fun start(args: List<String>, cwd: File, onStdout: (String) -> Unit, onStderr: (String) -> Unit, onExit: (String?) -> Unit): String? {
        this.args = args
        out = onStdout
        end = onExit
        beforeStart()
        return null
    }

    override fun stop() { stopped = true }

    fun line(s: String) = out(s)

    /** The process ends by itself (ToolProcess reports that with a message). */
    fun exit(msg: String) = end(msg)
}

/**
 * Tone signalling (DTMF, selcall, dual tones through multimon-ng): the output lines of every
 * system as multimon-ng prints them, the arguments, the log and its cap, the stored choice and
 * the life of the decoder processes.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class ToneSignalsTest {
    private val fake = FakeEngine()
    private var engineBefore: EngineApi? = null

    @Before fun setUp() {
        engineBefore = Engine.impl
        Engine.impl = fake.api
    }

    @After fun tearDown() { engineBefore?.let { Engine.impl = it } }

    // Line formats from third_party/multimon-ng: demod_dtmf.c verbprintf(0, "DTMF: %c\n"); selcall.c
    // prints "%s: " with the demodulator's name, then "%1X" per tone and "\n" after 60 ms without a
    // tone; demod_dualtone.c verbprintf(0, "DUALTONE: fs4,fs%d\n") with 5 or 7.
    @Test fun parsesEveryMode() {
        for (k in "0123456789ABCD*#") assertEquals("$k", parseToneLine(ToneSystem.DTMF, "DTMF: $k"))
        for (s in listOf(ToneSystem.ZVEI1, ToneSystem.ZVEI2, ToneSystem.ZVEI3, ToneSystem.DZVEI, ToneSystem.PZVEI, ToneSystem.CCIR, ToneSystem.EEA, ToneSystem.EIA)) {
            assertEquals(s.name, "12345", parseToneLine(s, "${s.id}: 12345"))
            assertEquals(s.name, "0123456789ABCDEF", parseToneLine(s, "${s.id}: 0123456789ABCDEF"))
            assertEquals(s.name, "12E45", parseToneLine(s, "${s.id}: 12E45"))
        }
        assertEquals("fs4,fs5", parseToneLine(ToneSystem.DUALTONE, "DUALTONE: fs4,fs5"))
        assertEquals("fs4,fs7", parseToneLine(ToneSystem.DUALTONE, "DUALTONE: fs4,fs7"))
    }

    @Test fun ignoresWhatIsNotASequence() {
        assertNull(parseToneLine(ToneSystem.DTMF, "DTMF: E"))
        assertNull(parseToneLine(ToneSystem.DTMF, "DTMF: 12"))
        assertNull(parseToneLine(ToneSystem.DTMF, "DTMF:"))
        assertNull(parseToneLine(ToneSystem.ZVEI1, "ZVEI2: 12345"))  // another system's line
        assertNull(parseToneLine(ToneSystem.ZVEI1, "ZVEI1: 12a45"))
        assertNull(parseToneLine(ToneSystem.ZVEI1, "ZVEI1: "))
        assertNull(parseToneLine(ToneSystem.EIA, "Enabled demodulators: EIA"))
        assertNull(parseToneLine(ToneSystem.DUALTONE, "DUALTONE: fs4,fs6"))
        assertNull(parseToneLine(ToneSystem.DZVEI, "ZVEI1: 12345"))  // "DZVEI" is not "ZVEI1"
        // a tone or two heard out of speech or out of another set's sequence
        assertNull(parseToneLine(ToneSystem.CCIR, "CCIR: 3"))
        assertNull(parseToneLine(ToneSystem.CCIR, "CCIR: AF"))
        assertEquals("FCE", parseToneLine(ToneSystem.ZVEI1, "ZVEI1: FCE"))
    }

    /** The repeat tone (E) becomes the digit before it; the raw digits stay in the entry. */
    @Test fun repeatToneIsExpanded() {
        for (s in ToneSystem.entries.filter { it != ToneSystem.DTMF && it != ToneSystem.DUALTONE }) {
            assertEquals(s.name, "12245", expandRepeatTone(s, "12E45"))
            assertEquals(s.name, "11111", expandRepeatTone(s, "1E1E1"))
            assertEquals(s.name, "1000", expandRepeatTone(s, "10E0"))
            assertEquals(s.name, "AA3", expandRepeatTone(s, "AE3"))  // also after a special tone
            assertEquals(s.name, "E12", expandRepeatTone(s, "E12"))  // nothing before it: stays
            assertEquals(s.name, "12345", expandRepeatTone(s, "12345"))
        }
        // DTMF has no repeat tone, the dual tones no digits: untouched
        assertEquals("1EE", expandRepeatTone(ToneSystem.DTMF, "1EE"))
        assertEquals("fs4,fs5", expandRepeatTone(ToneSystem.DUALTONE, "fs4,fs5"))
        val e = addToneEntry(emptyList(), 1, 446_000_000, ToneSystem.ZVEI1, "12E45").single()
        assertEquals("12E45", e.text)
        assertEquals("12245", e.digits)
    }

    /**
     * The repeat tone sits at E in each of multimon-ng's tables (ZVEI1 2600 Hz, ZVEI2/ZVEI3 970 Hz,
     * DZVEI 2400 Hz, CCIR/EEA 2110 Hz, EIA 459 Hz). PZVEI's table has 2400 Hz at E (and at 0 too,
     * so neither decodes); charts give its repeat tone as 2600 Hz.
     */
    @Test fun repeatToneIsAtEInMultimonsTables() {
        val repeatHz = mapOf(
            ToneSystem.ZVEI1 to 2600, ToneSystem.ZVEI2 to 970, ToneSystem.ZVEI3 to 970, ToneSystem.DZVEI to 2400,
            ToneSystem.PZVEI to 2400, ToneSystem.CCIR to 2110, ToneSystem.EEA to 2110, ToneSystem.EIA to 459,
        )
        for ((s, hz) in repeatHz) {
            val src = File("../third_party/multimon-ng/demod_${s.id.lowercase()}.c").readText()
            val table = Regex("_freq\\[16\\] = \\{([^}]*)\\}").find(src)!!.groupValues[1]
            val freqs = Regex("PHINC\\((\\d+)\\)").findAll(table).map { it.groupValues[1].toInt() }.toList()
            assertEquals(s.name, 16, freqs.size)
            assertEquals(s.name, hz, freqs["${s.repeatDigit}".toInt(16)])
        }
    }

    // Selcall/DTMF squelch. The addresses and codes are made up.

    @Test fun callCodeIsNormalized() {
        assertEquals("12A45", normalizeToneCall(" 12a-45 "))
        assertEquals("*0815#", normalizeToneCall("*0815#"))
        assertEquals("", normalizeToneCall("xyz"))
        assertEquals(TONE_CALL_MAX, normalizeToneCall("1".repeat(40)).length)
    }

    @Test fun callMatchesTheOwnAddressOrCode() {
        fun e(s: ToneSystem, t: String) = ToneEntry(0, 0, 446_000_000, s, t)
        assertTrue(toneCallMatches(e(ToneSystem.ZVEI1, "12345"), "12345"))
        assertTrue("dialled: the repeat tone expanded", toneCallMatches(e(ToneSystem.ZVEI1, "12E45"), "12245"))
        assertTrue("typed as sent", toneCallMatches(e(ToneSystem.CCIR, "12E45"), "12E45"))
        assertTrue("a tone heard before the call", toneCallMatches(e(ToneSystem.EEA, "712345"), "12345"))
        assertTrue(toneCallMatches(e(ToneSystem.DTMF, "*0815#"), "0815"))
        assertTrue(!toneCallMatches(e(ToneSystem.ZVEI1, "12346"), "12345"))
        assertTrue(!toneCallMatches(e(ToneSystem.ZVEI1, "1234"), "12345"))
        assertTrue(!toneCallMatches(e(ToneSystem.DTMF, "081"), "0815"))  // not yet all keys
        assertTrue(!toneCallMatches(e(ToneSystem.DUALTONE, "fs4,fs5"), "4"))
        assertTrue(!toneCallMatches(e(ToneSystem.ZVEI1, "12345"), ""))
    }

    /** A code none of the chosen systems can decode would never open the call squelch. */
    @Test fun callCodeMustBeDecodable() {
        assertTrue(toneCallPossible(setOf(ToneSystem.ZVEI1), "12E45"))
        assertTrue(toneCallPossible(setOf(ToneSystem.DTMF), "*0815#"))
        assertTrue(!toneCallPossible(setOf(ToneSystem.DUALTONE), "12345"))
        assertTrue(!toneCallPossible(setOf(ToneSystem.ZVEI1, ToneSystem.CCIR), "*12"))
        assertTrue(!toneCallPossible(setOf(ToneSystem.DTMF), "E12"))
        assertTrue(!toneCallPossible(setOf(ToneSystem.DTMF), "F12"))
        assertTrue(!toneCallPossible(setOf(ToneSystem.PZVEI), "10234"))  // PZVEI never decodes 0
        assertTrue(toneCallPossible(setOf(ToneSystem.DTMF, ToneSystem.ZVEI1), "*12"))
        assertTrue(!toneCallPossible(emptySet(), "12345"))
        assertTrue(!toneCallPossible(setOf(ToneSystem.ZVEI1), ""))
    }

    /** A steady carrier without speech (a spur, an idle repeater) closes it after a while; speech in between keeps it. */
    @Test fun callSquelchClosesOnAnIdleCarrier() {
        var now = 0L
        val q = CallSquelch { now }
        val f = 446_006_250L
        assertTrue(q.heard(ToneEntry(0, 0, f, ToneSystem.ZVEI1, "12345"), "12345"))
        assertTrue(q.update(f, carrier = true, idle = true))
        now += CALL_IDLE_MS - 1
        assertTrue(q.update(f, carrier = true, idle = true))
        assertTrue("speech restarts the idle time", q.update(f, carrier = true, idle = false))
        now += CALL_IDLE_MS - 1
        assertTrue(q.update(f, carrier = true, idle = true))
        now += CALL_IDLE_MS
        assertTrue(!q.update(f, carrier = true, idle = true))
    }

    /** Silent until the own call, open for the rest of its carrier on its channel, fading gaps kept. */
    @Test fun callSquelchOpensForTheCallAndClosesAfterTheCarrier() {
        var now = 1_000L
        val q = CallSquelch { now }
        val f = 446_006_250L
        assertTrue("closed before any call", !q.update(f, carrier = true))
        assertTrue(!q.heard(ToneEntry(0, 0, f, ToneSystem.ZVEI1, "54321"), "12345"))
        assertTrue(!q.update(f, carrier = true))
        assertTrue(q.heard(ToneEntry(0, 0, f, ToneSystem.ZVEI1, "12345"), "12345"))
        assertTrue(q.update(f, carrier = true))
        now += 60_000
        assertTrue("a long call stays open", q.update(f, carrier = true))
        now += CALL_HANG_MS - 1
        assertTrue("a gap shorter than the hang", q.update(f, carrier = false))
        assertTrue(q.update(f, carrier = true))
        now += CALL_HANG_MS
        assertTrue("closed once the carrier is gone for the hang", !q.update(f, carrier = false))
        assertTrue("and stays closed for the next transmission", !q.update(f, carrier = true))

        // another channel (tuned by hand or the scanner moving on) closes at once
        assertTrue(q.heard(ToneEntry(0, 0, f, ToneSystem.DTMF, "*0815#"), "0815"))
        assertTrue(q.update(f, carrier = true))
        assertTrue(!q.update(f + 12_500, carrier = true))
        assertTrue(!q.update(f, carrier = true))
        assertTrue(q.heard(ToneEntry(0, 0, f, ToneSystem.DTMF, "0815"), "0815"))
        assertTrue("between two channels of the scanner", !q.update(null, carrier = false))
        assertTrue(q.heard(ToneEntry(0, 0, f, ToneSystem.DTMF, "0815"), "0815"))
        q.reset()
        assertTrue(!q.update(f, carrier = true))
    }

    /** The runner hands over every new entry, and a DTMF entry each time a key joins it. */
    @Test fun runnerHandsOverEachEntry() {
        val tools = mutableListOf<FakeToneTool>()
        val r = ToneSignalRunner { FakeToneTool().also { tools += it } }
        val seen = mutableListOf<String>()
        r.onEntry = { seen += "${it.system.id}:${it.text}" }
        r.start(setOf(ToneSystem.DTMF, ToneSystem.ZVEI1), 439_000_000)
        for (k in "0815") tools[0].line("DTMF: $k")
        tools[1].line("ZVEI1: 12E45")
        tools[1].line("ZVEI1: 9")  // too short: no entry
        assertEquals(listOf("DTMF:0", "DTMF:08", "DTMF:081", "DTMF:0815", "ZVEI1:12E45"), seen)
        r.stop()
    }

    @Test fun callCodeIsStored() {
        val ctx = ApplicationProvider.getApplicationContext<android.content.Context>()
        Prefs(ctx).toneCall = "12345"
        assertEquals("12345", Prefs(ctx).toneCall)
        Prefs(ctx).toneCall = ""
        assertEquals("", Prefs(ctx).toneCall)
    }

    @Test fun argumentsPerSystem() {
        assertEquals(listOf("-q", "-t", "raw", "-a", "ZVEI1", "/c/f"), toneArgs(ToneSystem.ZVEI1, "/c/f"))
        assertEquals(listOf("-q", "-t", "raw", "-a", "DTMF", "/c/f"), toneArgs(ToneSystem.DTMF, "/c/f"))
        assertEquals(listOf("-q", "-t", "raw", "-a", "DUALTONE", "/c/f"), toneArgs(ToneSystem.DUALTONE, "/c/f"))
    }

    /** Every system the app offers is a demodulator of the shipped multimon-ng, for every ABI. */
    @Test fun shippedLibraryHasEveryDemodulator() {
        for (abi in listOf("arm64-v8a", "armeabi-v7a", "x86_64")) {
            val bytes = File("src/main/jniLibs/$abi/libmultimon.so").readBytes().toString(Charsets.ISO_8859_1)
            for (s in ToneSystem.entries) assertTrue("$abi: ${s.id}", "\u0000${s.id}\u0000" in bytes)
        }
    }

    @Test fun logKeepsTheNewest50() {
        var log = emptyList<ToneEntry>()
        for (i in 0 until 60) log = addToneEntry(log, 1000L * i, 446_000_000, ToneSystem.ZVEI1, "%05d".format(i))
        assertEquals(TONE_LOG_MAX, log.size)
        assertEquals("00059", log.first().text)
        assertEquals("00010", log.last().text)
    }

    @Test fun dtmfKeysMakeOneSequence() {
        var log = emptyList<ToneEntry>()
        for ((i, k) in "1234".withIndex()) log = addToneEntry(log, 10_000L + 300 * i, 145_000_000, ToneSystem.DTMF, "$k")
        assertEquals(1, log.size)
        assertEquals("1234", log[0].text)
        assertEquals(10_000L, log[0].time)
        assertEquals(10_900L, log[0].last)
        // a pause longer than 2 s, another channel or a selcall in between start a new entry
        log = addToneEntry(log, 10_900L + DTMF_GAP_MS + 1, 145_000_000, ToneSystem.DTMF, "5")
        log = addToneEntry(log, 13_000L, 145_012_500, ToneSystem.DTMF, "6")
        log = addToneEntry(log, 13_100L, 145_012_500, ToneSystem.ZVEI1, "12345")
        log = addToneEntry(log, 13_200L, 145_012_500, ToneSystem.DTMF, "7")
        assertEquals(listOf("7", "12345", "6", "5", "1234"), log.map { it.text })
        // selcall lines are never merged
        log = addToneEntry(log, 13_300L, 145_012_500, ToneSystem.ZVEI1, "12345")
        assertEquals(6, log.size)
    }

    @Test fun choiceIsStored() {
        val ctx = ApplicationProvider.getApplicationContext<android.content.Context>()
        Prefs(ctx).toneSystems = setOf(ToneSystem.DUALTONE, ToneSystem.DTMF, ToneSystem.CCIR)
        assertEquals(setOf(ToneSystem.DTMF, ToneSystem.CCIR, ToneSystem.DUALTONE), Prefs(ctx).toneSystems)
        Prefs(ctx).toneSystems = ToneSystem.entries.toSet()
        assertEquals(ToneSystem.entries.toSet(), Prefs(ctx).toneSystems)
        Prefs(ctx).toneSystems = emptySet()
        assertEquals(emptySet<ToneSystem>(), Prefs(ctx).toneSystems)
        // a name a later version does not know any more is left out
        assertEquals(setOf(ToneSystem.DTMF, ToneSystem.ZVEI2), parseToneSystems("DTMF,FOO,ZVEI2"))
        assertEquals(emptySet<ToneSystem>(), parseToneSystems(null))
    }

    @Test fun runnerStartsOneProcessPerSystemAndStopsThemAll() {
        val tools = mutableListOf<FakeToneTool>()
        val r = ToneSignalRunner { FakeToneTool().also { tools += it } }
        r.start(setOf(ToneSystem.CCIR, ToneSystem.DTMF), 439_000_000)
        assertEquals(listOf("DTMF", "CCIR"), tools.map { it.args[4] })
        @Suppress("UNCHECKED_CAST")
        val taps = (fake.last("setPcmTaps") as Array<String>).toList()
        assertEquals(tools.map { it.args.last() }, taps)
        assertTrue(r.isRunning(439_000_000, setOf(ToneSystem.DTMF, ToneSystem.CCIR)))

        tools[1].line("CCIR: 12345")
        tools[0].line("DTMF: 9")
        assertEquals(listOf("9", "12345"), r.log.value.map { it.text })
        assertEquals(439_000_000L, r.log.value[0].freqHz)

        r.stop()
        assertTrue(tools.all { it.stopped })
        @Suppress("UNCHECKED_CAST")
        assertEquals(0, (fake.last("setPcmTaps") as Array<String>).size)
        // what a stopped process still prints (the end of its last line) is not taken
        tools[1].line("CCIR: 678")
        assertEquals(2, r.log.value.size)

        // a new run: other FIFO names, the old processes stay out
        r.start(setOf(ToneSystem.ZVEI1), 440_000_000)
        assertEquals(3, tools.size)
        assertTrue(tools[2].args.last() !in taps)
        tools[0].line("DTMF: 1")
        tools[2].line("ZVEI1: 54321")
        assertEquals(listOf("54321", "9", "12345"), r.log.value.map { it.text })
        assertEquals(440_000_000L, r.log.value[0].freqHz)
        r.clear()
        assertEquals(0, r.log.value.size)
        r.stop()
    }

    @Test fun runnerStartsNothingWhenNoLongerWanted() {
        val tools = mutableListOf<FakeToneTool>()
        val r = ToneSignalRunner { FakeToneTool().also { tools += it } }
        r.start(setOf(ToneSystem.DTMF), 439_000_000) { false }
        assertEquals(0, tools.size)
        assertEquals(0, fake.count("setPcmTaps"))
        r.stop()  // nothing ran: the taps (maybe the pager's) are left alone
        assertEquals(0, fake.count("setPcmTaps"))
    }

    /** A start whose processes are coming up when it stops being wanted (the radio retuned) is thrown away whole. */
    @Test fun runnerDropsAStartThatCameTooLate() {
        val tools = mutableListOf<FakeToneTool>()
        var wanted = true
        val r = ToneSignalRunner { FakeToneTool().also { t -> t.beforeStart = { wanted = false }; tools += t } }
        r.start(setOf(ToneSystem.DTMF), 439_000_000) { wanted }
        assertEquals(1, tools.size)
        assertTrue(tools[0].stopped)
        assertEquals(null, r.runningSystems())
        assertEquals(0, fake.count("setPcmTaps"))
        tools[0].line("DTMF: 1")
        assertEquals(0, r.log.value.size)
    }

    /** The scanner keeps the processes and moves the label: lines go to the channel heard, none between channels. */
    @Test fun runnerLabelsLinesWithTheChannel() {
        val tools = mutableListOf<FakeToneTool>()
        var now = 0L
        val r = ToneSignalRunner({ now }) { FakeToneTool().also { tools += it } }
        r.relabel(145_000_000)
        r.start(setOf(ToneSystem.ZVEI1), null)  // keeps the label
        assertTrue(r.isRunning(145_000_000, setOf(ToneSystem.ZVEI1)))
        now += 1_000
        tools[0].line("ZVEI1: 11111")
        r.relabel(null)
        tools[0].line("ZVEI1: 22222")
        r.relabel(146_000_000)
        now += 1_000
        tools[0].line("ZVEI1: 33333")
        assertEquals(listOf("33333" to 146_000_000L, "11111" to 145_000_000L), r.log.value.map { it.text to it.freqHz })
        assertEquals(1, tools.size)
        r.stop()
    }

    /**
     * A line that ends just after the scanner moved on was mostly heard on the channel before
     * (multimon-ng ends a sequence 60 ms after its last tone): dropped, not put down for the new one.
     */
    @Test fun runnerDropsALineThatEndsRightAfterAMove() {
        val tools = mutableListOf<FakeToneTool>()
        var now = 10_000L
        val r = ToneSignalRunner({ now }) { FakeToneTool().also { tools += it } }
        r.start(setOf(ToneSystem.ZVEI1), 145_000_000)
        r.relabel(146_000_000)
        now += TONE_RELABEL_GUARD_MS - 1
        tools[0].line("ZVEI1: 12345")  // channel A's call, ended on B
        assertEquals(0, r.log.value.size)
        now += 1
        tools[0].line("ZVEI1: 54321")
        assertEquals(listOf("54321" to 146_000_000L), r.log.value.map { it.text to it.freqHz })
        r.relabel(146_000_000)  // the same channel again: no new guard
        tools[0].line("ZVEI1: 67890")
        assertEquals(2, r.log.value.size)
        r.stop()
    }

    /** An exit the runner caused (or that came with the engine closing the tap) leaves no error after the stop. */
    @Test fun runnerStopClearsTheError() {
        val tools = mutableListOf<FakeToneTool>()
        val tasks = mutableListOf<() -> Unit>()
        val r = ToneSignalRunner(later = { _, task -> tasks += task }) { FakeToneTool().also { tools += it } }
        r.start(setOf(ToneSystem.DTMF), 145_000_000)
        // a multimon-ng that crashes again after every restart: the error shows once the tries are used up
        tools.last().exit("multimon hat sich beendet (Code 139)")
        while (tasks.isNotEmpty()) {
            tasks.removeAt(0)()
            tools.last().exit("multimon hat sich beendet (Code 139)")
        }
        assertEquals("multimon hat sich beendet (Code 139)", r.error.value)
        r.stop()
        assertEquals(null, r.error.value)
        tools.last().exit("late")  // an exit after the stop is not reported, nor restarted
        assertEquals(null, r.error.value)
        assertTrue(tasks.isEmpty())

        // the stick unplugged: the engine closes the tap, multimon-ng ends (code 0) and a restart
        // is scheduled; the radio stops the runner before its wait is over (Radio.recover), so the
        // restart starts nothing and no error is left (a restarted multimon-ng would otherwise wait
        // in open() for a writer that never comes)
        r.start(setOf(ToneSystem.DTMF), 145_000_000)
        val made = tools.size
        tools.last().exit("multimon hat sich beendet (Code 0)")
        assertNull(r.error.value)
        r.stop()
        tasks.removeAt(0)()
        assertEquals(made, tools.size)
        assertNull(r.error.value)
    }

    /**
     * A multimon-ng that ends by itself is started again on its FIFO after 1, 3 and 10 s, without
     * touching the taps (the engine reconnects the FIFO when the new reader opens it); the error
     * shows only once the tries are used up, and a process that ran for a minute gets them back.
     */
    @Test fun runnerRestartsAProcessThatEndedByItself() {
        val tools = mutableListOf<FakeToneTool>()
        val tasks = mutableListOf<Pair<Long, () -> Unit>>()
        var now = 0L
        val r = ToneSignalRunner({ now }, { ms, task -> tasks += ms to task }) { FakeToneTool().also { tools += it } }
        r.start(setOf(ToneSystem.DTMF, ToneSystem.ZVEI1), 439_000_000)
        val taps = fake.count("setPcmTaps")
        val zveiArgs = tools[1].args
        val crash = "multimon hat sich beendet (Code 139)"
        for ((i, wait) in TONE_RESTART_DELAYS_MS.withIndex()) {
            tools.last().exit(crash)
            assertNull("no error while it is restarted", r.error.value)
            assertEquals(wait, tasks.single().first)
            tasks.removeAt(0).second()
            assertEquals(3 + i, tools.size)
            assertEquals("the same arguments and FIFO", zveiArgs, tools.last().args)
            now += 5_000
        }
        assertEquals("the taps are left as they are", taps, fake.count("setPcmTaps"))
        tools.last().line("ZVEI1: 12345")
        assertEquals(listOf("12345"), r.log.value.map { it.text })
        tools.last().exit(crash)
        assertEquals("tries used up: the error shows", crash, r.error.value)
        assertTrue(tasks.isEmpty())
        // the other system ran on all the time
        tools[0].line("DTMF: 7")
        assertEquals(2, r.log.value.size)

        // ran stably for a minute: the tries start afresh
        tools[0].exit(crash)
        tasks.removeAt(0).second()
        now += TONE_RESTART_STABLE_MS
        tools.last().exit(crash)
        assertEquals(TONE_RESTART_DELAYS_MS[0], tasks.single().first)

        // stopped before the wait is over: nothing is started
        val made = tools.size
        r.stop()
        tasks.removeAt(0).second()
        assertEquals(made, tools.size)
        assertTrue(tools.all { it.stopped })
        assertNull(r.error.value)
    }

    /** A process that ends while the others of its run are still starting is restarted once the run takes over. */
    @Test fun runnerRestartsAProcessThatEndedWhileStarting() {
        val tools = mutableListOf<FakeToneTool>()
        val tasks = mutableListOf<Pair<Long, () -> Unit>>()
        val r = ToneSignalRunner(later = { ms, task -> tasks += ms to task }) {
            FakeToneTool().also { t -> if (tools.isEmpty()) t.beforeStart = { t.exit("multimon hat sich beendet (Code 1)") }; tools += t }
        }
        r.start(setOf(ToneSystem.DTMF, ToneSystem.ZVEI1), 439_000_000)
        assertEquals(setOf(ToneSystem.DTMF, ToneSystem.ZVEI1), r.runningSystems())
        assertEquals(TONE_RESTART_DELAYS_MS[0], tasks.single().first)
        assertNull(r.error.value)
        tasks.removeAt(0).second()
        assertEquals(3, tools.size)
        assertEquals(tools[0].args, tools[2].args)
        tools[2].line("DTMF: 5")
        assertEquals(listOf("5"), r.log.value.map { it.text })
        r.stop()
    }

    /** A restart that is coming up when the runner stops is thrown away. */
    @Test fun runnerDropsARestartThatCameTooLate() {
        val tools = mutableListOf<FakeToneTool>()
        val tasks = mutableListOf<() -> Unit>()
        lateinit var r: ToneSignalRunner
        r = ToneSignalRunner(later = { _, task -> tasks += task }) {
            FakeToneTool().also { t -> if (tools.size == 1) t.beforeStart = { r.stop() }; tools += t }
        }
        r.start(setOf(ToneSystem.DTMF), 439_000_000)
        tools[0].exit("multimon hat sich beendet (Code 1)")
        tasks.single()()
        assertEquals(2, tools.size)
        assertTrue(tools[1].stopped)
        assertEquals(null, r.runningSystems())
        tools[1].line("DTMF: 1")
        assertEquals(0, r.log.value.size)
    }

    @Test fun runnerLeavesNothingWhenAStartFails() {
        val tools = mutableListOf<FakeToneTool>()
        val r = ToneSignalRunner { FakeToneTool().also { it.failFifo = tools.size == 1; tools += it } }
        r.start(setOf(ToneSystem.DTMF, ToneSystem.ZVEI1), 439_000_000)
        assertTrue(r.error.value!!.contains("no space"))
        assertTrue(tools[0].stopped)
        assertTrue(!r.isRunning(439_000_000, setOf(ToneSystem.DTMF, ToneSystem.ZVEI1)))
        assertTrue("no tap was set", synchronized(fake.calls) { fake.calls.filter { it.name == "setPcmTaps" }.all { (it.args[0] as Array<*>).isEmpty() } })
    }
}
