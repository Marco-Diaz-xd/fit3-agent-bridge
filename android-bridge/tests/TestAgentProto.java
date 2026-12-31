import io.fit3agent.bridge.AgentProto;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.List;
import java.util.Random;

public final class TestAgentProto {
    private static void check(boolean ok, String msg) {
        if (!ok) throw new AssertionError(msg);
    }

    public static void main(String[] args) {
        byte[] vec = "123456789".getBytes(StandardCharsets.US_ASCII);
        check(AgentProto.crc16Arc(vec, 0, vec.length) == 0xBB3D, "CRC16-ARC vector");
        check(AgentProto.MIN_FRAME_LEN == 20, "MIN_FRAME_LEN == 20");
        byte[] minFrame = AgentProto.encodeFrame('k', 0, 0, 0, null);
        check(minFrame.length == AgentProto.MIN_FRAME_LEN, "actual min frame == 20 bytes");
        check(AgentProto.decodeFrame(minFrame) != null, "min frame decodes");
        check(AgentProto.decodeFrame(Arrays.copyOf(minFrame, 19)) == null, "19-byte frame rejected");

        byte[] raw = new byte[]{0x00, 0x01, 0x7F, (byte) 0x80, (byte) 0xFF};
        byte[] wire = AgentProto.encodeFrame('r', 65535, raw.length, 0, raw);
        check(wire.length <= AgentProto.FRAME_MAX && wire[wire.length - 1] == ';', "wire bounds/sentinel");
        for (byte b : wire) check(b != 0, "no NUL on wire");
        AgentProto.FaFrame dec = AgentProto.decodeFrame(wire);
        check(dec != null && dec.kind == 'r' && dec.seq == 65535 && Arrays.equals(dec.data, raw), "roundtrip");

        byte[] badCrc = Arrays.copyOf(wire, wire.length);
        badCrc[badCrc.length - 2] = (badCrc[badCrc.length - 2] == 'A') ? (byte) 'B' : (byte) 'A';
        check(AgentProto.decodeFrame(badCrc) == null, "reject bad crc");
        check(AgentProto.decodeFrame("FA1|r|1|129|0|0|0000|;".getBytes(StandardCharsets.US_ASCII)) == null, "reject tot>128");
        check(AgentProto.decodeFrame("FA1|d|1|0|0|0|0000|;".getBytes(StandardCharsets.US_ASCII)) == null, "reject legacy d");

        // Verified SM-R390 btsnooz vector: 0x0027 -> header CRC 0x1A40
        check(AgentProto.crc16Arc(new byte[]{0x00, 0x27}, 0, 2) == 0x1A40, "SM-R390 hdr CRC 0x1a40");
        byte[] msg = AgentProto.encodeFrame('r', 42, 6, 0, "BAT OK".getBytes(StandardCharsets.US_ASCII));
        byte[] sap25 = AgentProto.packSapSvc25(msg, 0);
        int bodyLen25 = 4 + msg.length;
        check(sap25.length == 10 + msg.length && sap25[6] == 0x19 && sap25[7] == 0x19, "sap25 framing");
        int gotHdr = ((sap25[2] & 0xFF) << 8) | (sap25[3] & 0xFF);
        check(gotHdr == AgentProto.crc16Arc(sap25, 0, 2), "sap25 hdr crc");
        int gotBody = ((sap25[4 + bodyLen25] & 0xFF) << 8) | (sap25[5 + bodyLen25] & 0xFF);
        check(gotBody == AgentProto.crc16Arc(sap25, 4, bodyLen25), "sap25 body crc");

        byte[] f1 = AgentProto.packSapSvc7Reply(
                AgentProto.encodeFrame('q', 1, 6, 0, "STATUS".getBytes(StandardCharsets.US_ASCII)),
                AgentProto.FA_SEQ_ID_RESERVED, 0);
        byte[] f2 = AgentProto.packSapSvc7Reply(
                AgentProto.encodeFrame('b', 1, 0, 0, null),
                AgentProto.FA_SEQ_ID_RESERVED, 0);
        byte[] bad = Arrays.copyOf(f1, f1.length);
        bad[bad.length - 1] ^= (byte) 0xFF;
        byte[] noise = new byte[]{(byte) 0xFF, (byte) 0xFF, 0x11, 0x22, 0x33};
        byte[] stream = new byte[noise.length + bad.length + f1.length + f2.length];
        int p = 0;
        for (byte[] part : new byte[][]{noise, bad, f1, f2}) {
            System.arraycopy(part, 0, stream, p, part.length);
            p += part.length;
        }
        AgentProto.SapResyncDecoder d = new AgentProto.SapResyncDecoder();
        Random rng = new Random(1234);
        int found = 0, pos = 0;
        while (pos < stream.length) {
            int step = 1 + rng.nextInt(7);
            int end = Math.min(stream.length, pos + step);
            for (AgentProto.SapMsg m : d.feed(Arrays.copyOfRange(stream, pos, end))) {
                check(m.seqId == AgentProto.FA_SEQ_ID_RESERVED, "reserved seq_id");
                check(AgentProto.decodeFrame(m.payload) != null, "valid inner frame");
                found++;
            }
            pos = end;
        }
        check(found == 2, "expected 2 frames, got " + found);

        for (String c : new String[]{"PING", "BAT", "STATUS", "HOST", "CRON", "CUSTOM", "ASK:hello"}) {
            check(AgentProto.isAllowedCmd(c), "allowed: " + c);
        }
        check(!AgentProto.isAllowedCmd("SYNC"), "SYNC removed");
        check(AgentProto.isAllowedCmd("APPROVE:1"), "APPROVE:1 ok");
        check(AgentProto.isAllowedCmd("APPROVE:9999"), "APPROVE:9999 ok");
        check(AgentProto.isAllowedCmd("DENY:42"), "DENY:42 ok");
        check(!AgentProto.isAllowedCmd("APPROVE:0"), "APPROVE:0 rejected");
        check(!AgentProto.isAllowedCmd("APPROVE:10000"), "APPROVE:10000 rejected");
        check(!AgentProto.isAllowedCmd("DENY:1a"), "DENY:1a rejected");
        check(!AgentProto.isAllowedCmd("APPROVE:"), "empty APPROVE rejected");
        check(AgentProto.isAllowedCmd("ASK:" + "A".repeat(44)), "44-char ASK ok");
        check(!AgentProto.isAllowedCmd("ASK:" + "A".repeat(45)), "45-char ASK rejected");
        check(!AgentProto.isAllowedCmd("ASK:"), "empty ASK rejected");
        check(!AgentProto.isAllowedCmd("rm -rf /"), "shell rejected");
        check(AgentProto.isSeqNewer(0, 65535, true) && !AgentProto.isSeqNewer(65535, 65535, true), "RFC1982");
        check(AgentProto.sanitizeAscii("L1\nL2\tX", 128).equals("L1\nL2?X"), "keep LF");
        List<byte[]> s150 = AgentProto.splitChunks(new byte[150]);
        check(s150.size() == 3 && s150.get(2).length == 32, "capped at 128");

        System.out.println("ALL JAVA AGENT BRIDGE PROTO TESTS PASSED (wire_len=" + wire.length + ")");
    }
}
