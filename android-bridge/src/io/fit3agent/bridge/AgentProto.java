package io.fit3agent.bridge;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Base64;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

/**
 * Pure Java protocol module mirroring watch-app/agent_proto.h.
 *
 * Wire format (printable ASCII, zero NUL bytes, trailing ';' sentinel, <= 96 bytes):
 *   FA1|<kind>|<seq>|<tot>|<off>|<len>|<crc4>|<payload_b64url>;
 */
public final class AgentProto {
    public static final int FA_SEQ_ID_RESERVED = 0xFFFFFFFA;
    public static final int SVC_NOTIFY = 7;
    public static final int SVC_INBOUND = 25;

    public static final int MSG_MAX = 128;
    public static final int CHUNK_MAX = 48;
    public static final int FRAME_MAX = 96;
    public static final int MIN_FRAME_LEN = 20; // "FA1|k|0|0|0|0|0000|;" = 20

    public static final String GATT_SVC_STR = "00001a1a-0000-1000-8000-00805f9b34fb";
    public static final String GATT_NOTIFY_STR = "797ae4e9-2e58-4fe8-b48d-b5c79599fb9b";
    public static final String GATT_WRITE_STR = "63e30bad-4206-4596-839f-e47cbf7a4b5d";
    public static final String GATT_CCCD_STR = "00002902-0000-1000-8000-00805f9b34fb";

    // Keep synchronized with watch-app/brand_config.h and config/config.json -> ops.
    public static final Set<String> ALLOWLIST = new HashSet<>(
            Arrays.asList("PING", "BAT", "STATUS", "HOST", "CRON", "CUSTOM")
    );
    public static final int ASK_MAX_LEN = 44;
    public static final int APPROVAL_ID_MAX = 9999;

    public static boolean isValidApprovalDigits(String s) {
        if (s == null || s.isEmpty() || s.length() > 4) return false;
        int val = 0;
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c < '0' || c > '9') return false;
            val = val * 10 + (c - '0');
        }
        return val >= 1 && val <= APPROVAL_ID_MAX;
    }

    public static boolean isAllowedCmd(String cmd) {
        if (cmd == null) return false;
        if (ALLOWLIST.contains(cmd)) return true;
        if (cmd.startsWith("APPROVE:")) return isValidApprovalDigits(cmd.substring(8));
        if (cmd.startsWith("DENY:")) return isValidApprovalDigits(cmd.substring(5));
        if (cmd.startsWith("ASK:")) {
            String q = cmd.substring(4);
            if (q.trim().isEmpty() || q.length() > ASK_MAX_LEN) return false;
            for (int i = 0; i < q.length(); i++) {
                char c = q.charAt(i);
                if (c < 32 || c >= 127) return false;
            }
            return true;
        }
        return false;
    }

    public static List<byte[]> splitChunks(byte[] raw) {
        List<byte[]> out = new ArrayList<>();
        if (raw == null || raw.length == 0) return out;
        int limit = Math.min(raw.length, MSG_MAX);
        for (int off = 0; off < limit; off += CHUNK_MAX) {
            int end = Math.min(limit, off + CHUNK_MAX);
            out.add(Arrays.copyOfRange(raw, off, end));
        }
        return out;
    }

    private AgentProto() {}

    public static final class FaFrame {
        public final char kind;
        public final int seq;
        public final int tot;
        public final int off;
        public final byte[] data;

        public FaFrame(char kind, int seq, int tot, int off, byte[] data) {
            this.kind = kind;
            this.seq = seq & 0xFFFF;
            this.tot = tot;
            this.off = off;
            this.data = data;
        }
    }

    public static final class SapMsg {
        public final int seqId;
        public final byte[] payload;

        public SapMsg(int seqId, byte[] payload) {
            this.seqId = seqId;
            this.payload = payload;
        }
    }

    public static int crc16Arc(byte[] data, int off, int len) {
        int crc = 0;
        for (int i = 0; i < len; i++) {
            crc ^= (data[off + i] & 0xFF);
            for (int k = 0; k < 8; k++) {
                crc = ((crc & 1) != 0) ? ((crc >>> 1) ^ 0xA001) : (crc >>> 1);
            }
        }
        return crc & 0xFFFF;
    }

    public static String sanitizeAscii(String s, int limit) {
        if (s == null) return "";
        StringBuilder sb = new StringBuilder(Math.min(s.length(), limit));
        for (int i = 0; i < s.length() && sb.length() < limit; i++) {
            char c = s.charAt(i);
            sb.append((c == '\n' || (c >= 32 && c < 127)) ? c : '?');
        }
        return sb.toString();
    }

    public static boolean isSeqNewer(int cand, int last, boolean hasLast) {
        if (!hasLast) return true;
        int diff = (cand - last) & 0xFFFF;
        return diff > 0 && diff <= 32768;
    }

    public static boolean isValidKind(char kind) {
        return kind == 'q' || kind == 'b' || kind == 'r' || kind == 'p' || kind == 'a' || kind == 'k';
    }

    public static byte[] encodeFrame(char kind, int seq, int tot, int off, byte[] chunk) {
        if (!isValidKind(kind)) throw new IllegalArgumentException("bad kind: " + kind);
        int clen = (chunk == null) ? 0 : chunk.length;
        if (tot < 0 || tot > MSG_MAX || off < 0 || off > tot || clen > tot - off || clen > CHUNK_MAX) {
            throw new IllegalArgumentException("chunk bounds out of range");
        }
        String b64 = (clen == 0) ? "" : Base64.getUrlEncoder().withoutPadding().encodeToString(chunk);
        String hdr = "FA1|" + kind + "|" + (seq & 0xFFFF) + "|" + tot + "|" + off + "|" + clen + "|";
        byte[] crcInput = (hdr + b64).getBytes(StandardCharsets.US_ASCII);
        int crc = crc16Arc(crcInput, 0, crcInput.length);
        String frame = hdr + String.format(Locale.US, "%04x", crc) + "|" + b64 + ";";
        byte[] out = frame.getBytes(StandardCharsets.US_ASCII);
        if (out.length > FRAME_MAX) {
            throw new IllegalArgumentException("encoded frame exceeds " + FRAME_MAX + " bytes: " + out.length);
        }
        return out;
    }

    private static int parseU16Dec(byte[] src, int start, int end) {
        int n = end - start;
        if (n <= 0 || n > 5) return -1;
        int v = 0;
        for (int i = start; i < end; i++) {
            int b = src[i] & 0xFF;
            if (b < '0' || b > '9') return -1;
            v = v * 10 + (b - '0');
            if (v > 65535) return -1;
        }
        return v;
    }

    private static int parseHex16(byte[] src, int start) {
        int v = 0;
        for (int i = 0; i < 4; i++) {
            int b = src[start + i] & 0xFF;
            int d;
            if (b >= '0' && b <= '9') d = b - '0';
            else if (b >= 'a' && b <= 'f') d = b - 'a' + 10;
            else if (b >= 'A' && b <= 'F') d = b - 'A' + 10;
            else return -1;
            v = (v << 4) | d;
        }
        return v;
    }

    public static FaFrame decodeFrame(byte[] src) {
        if (src == null || src.length < MIN_FRAME_LEN || src.length > FRAME_MAX) return null;
        if (src[0] != 'F' || src[1] != 'A' || src[2] != '1' || src[3] != '|') return null;
        if (src[src.length - 1] != ';') return null;

        int[] sep = new int[7];
        int ns = 0;
        int bodyEnd = src.length - 1;
        for (int i = 0; i < bodyEnd && ns < 7; i++) {
            if (src[i] == '|') sep[ns++] = i;
        }
        if (ns != 7 || sep[0] != 3 || sep[1] - sep[0] != 2) return null;
        char kind = (char) (src[sep[0] + 1] & 0xFF);
        if (!isValidKind(kind)) return null;

        int seq = parseU16Dec(src, sep[1] + 1, sep[2]);
        int tot = parseU16Dec(src, sep[2] + 1, sep[3]);
        int off = parseU16Dec(src, sep[3] + 1, sep[4]);
        int len = parseU16Dec(src, sep[4] + 1, sep[5]);
        if (seq < 0 || tot < 0 || off < 0 || len < 0) return null;
        if (sep[6] - sep[5] != 5) return null;
        if (tot > MSG_MAX || off > tot || len > tot - off || len > CHUNK_MAX) return null;

        int wantCrc = parseHex16(src, sep[5] + 1);
        if (wantCrc < 0) return null;

        int crcLen1 = sep[5] + 1;
        int payStart = sep[6] + 1;
        int payLen = bodyEnd - payStart;
        byte[] crcBuf = new byte[crcLen1 + payLen];
        System.arraycopy(src, 0, crcBuf, 0, crcLen1);
        if (payLen > 0) System.arraycopy(src, payStart, crcBuf, crcLen1, payLen);
        if (crc16Arc(crcBuf, 0, crcBuf.length) != wantCrc) return null;

        byte[] decoded;
        if (payLen == 0) {
            decoded = new byte[0];
        } else {
            if ((payLen & 3) == 1) return null;
            for (int i = payStart; i < bodyEnd; i++) {
                int c = src[i] & 0xFF;
                boolean ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
                        || (c >= '0' && c <= '9') || c == '-' || c == '_';
                if (!ok) return null;
            }
            try {
                decoded = Base64.getUrlDecoder().decode(new String(src, payStart, payLen, StandardCharsets.US_ASCII));
            } catch (IllegalArgumentException e) {
                return null;
            }
        }
        if (decoded.length != len) return null;
        return new FaFrame(kind, seq, tot, off, decoded);
    }

    /**
     * SM-R390 SAP service 25 single frame using the 4-byte header:
     *   [Lhi, Llo, hdrCrcHi, hdrCrcLo] + body (00, stream, 19, 19, msg) + [bodyCrcHi, bodyCrcLo]
     */
    public static byte[] packSapSvc25(byte[] msg, int streamNum) {
        int bodyLen = 4 + msg.length;
        if (bodyLen > 512) throw new IllegalArgumentException("SAP body > 512");
        byte[] out = new byte[4 + bodyLen + 2];
        out[0] = (byte) ((bodyLen >>> 8) & 0xFF);
        out[1] = (byte) (bodyLen & 0xFF);
        int hdrCrc = crc16Arc(out, 0, 2);
        out[2] = (byte) ((hdrCrc >>> 8) & 0xFF);
        out[3] = (byte) (hdrCrc & 0xFF);
        out[4] = 0x00;
        out[5] = (byte) (streamNum & 0xFF);
        out[6] = (byte) SVC_INBOUND;
        out[7] = (byte) SVC_INBOUND;
        System.arraycopy(msg, 0, out, 8, msg.length);
        int bodyCrc = crc16Arc(out, 4, bodyLen);
        out[4 + bodyLen] = (byte) ((bodyCrc >>> 8) & 0xFF);
        out[5 + bodyLen] = (byte) (bodyCrc & 0xFF);
        return out;
    }

    public static byte[] packSapSvc7Reply(byte[] msg, int seqId, int streamNum) {
        int bodyLen = 4 + 9 + msg.length;
        if (bodyLen > 512) throw new IllegalArgumentException("SAP body > 512");
        byte[] out = new byte[4 + bodyLen + 2];
        out[0] = (byte) ((bodyLen >>> 8) & 0xFF);
        out[1] = (byte) (bodyLen & 0xFF);
        int hdrCrc = crc16Arc(out, 0, 2);
        out[2] = (byte) ((hdrCrc >>> 8) & 0xFF);
        out[3] = (byte) (hdrCrc & 0xFF);
        out[4] = 0x00;
        out[5] = (byte) (streamNum & 0xFF);
        out[6] = (byte) SVC_NOTIFY;
        out[7] = (byte) SVC_NOTIFY;
        out[8] = (byte) 0x8A;
        out[9] = 0x02;
        out[10] = 0x01;
        out[11] = (byte) (seqId & 0xFF);
        out[12] = (byte) ((seqId >>> 8) & 0xFF);
        out[13] = (byte) ((seqId >>> 16) & 0xFF);
        out[14] = (byte) ((seqId >>> 24) & 0xFF);
        out[15] = 0x0A;
        out[16] = (byte) msg.length;
        System.arraycopy(msg, 0, out, 17, msg.length);
        int bodyCrc = crc16Arc(out, 4, bodyLen);
        out[4 + bodyLen] = (byte) ((bodyCrc >>> 8) & 0xFF);
        out[5 + bodyLen] = (byte) (bodyCrc & 0xFF);
        return out;
    }

    public static final class SapResyncDecoder {
        private final byte[] buf = new byte[2048];
        private int len = 0;

        public synchronized void reset() {
            len = 0;
        }

        private void dropFront(int n) {
            if (n <= 0) return;
            if (n >= len) {
                len = 0;
                return;
            }
            System.arraycopy(buf, n, buf, 0, len - n);
            len -= n;
        }

        public synchronized List<SapMsg> feed(byte[] chunk) {
            List<SapMsg> out = new ArrayList<>();
            if (chunk == null || chunk.length == 0) return out;
            if (len + chunk.length > buf.length) {
                int keep = Math.min(len, 512);
                if (keep < len) dropFront(len - keep);
                if (chunk.length >= buf.length) {
                    System.arraycopy(chunk, chunk.length - 512, buf, 0, 512);
                    len = 512;
                }
            }
            if (len + chunk.length <= buf.length) {
                System.arraycopy(chunk, 0, buf, len, chunk.length);
                len += chunk.length;
            }

            while (len >= 4) {
                int hdrLen = 0;
                int bodyLen = 0;
                int candLen = ((buf[0] & 0xFF) << 8) | (buf[1] & 0xFF);
                int candHdrCrc = ((buf[2] & 0xFF) << 8) | (buf[3] & 0xFF);
                if (candLen >= 4 && candLen <= 1024 && crc16Arc(buf, 0, 2) == candHdrCrc) {
                    hdrLen = 4;
                    bodyLen = candLen;
                } else {
                    int l0 = buf[0] & 0xFF;
                    int l1 = buf[1] & 0xFF;
                    if (l0 == l1 && l0 >= 4) {
                        if (len < 6) break;
                        int flags = buf[2] & 0xFF;
                        int s0 = buf[4] & 0xFF;
                        int s1 = buf[5] & 0xFF;
                        if ((flags & 0xC6) == 0 && s0 == s1 && s0 <= 64) {
                            hdrLen = 2;
                            bodyLen = l0;
                        }
                    }
                }
                if (hdrLen == 0) {
                    dropFront(1);
                    continue;
                }
                int total = hdrLen + bodyLen + 2;
                if (len < total) break;
                int gotCrc = ((buf[hdrLen + bodyLen] & 0xFF) << 8) | (buf[hdrLen + bodyLen + 1] & 0xFF);
                if (crc16Arc(buf, hdrLen, bodyLen) != gotCrc) {
                    dropFront(1);
                    continue;
                }
                int flags = buf[hdrLen] & 0xFF;
                int svc0 = buf[hdrLen + 2] & 0xFF;
                int svc1 = buf[hdrLen + 3] & 0xFF;
                if ((flags & 0xC6) == 0 && svc0 == SVC_NOTIFY && svc1 == SVC_NOTIFY && bodyLen >= 13
                        && (buf[hdrLen + 4] & 0xFF) == 0x8A
                        && (buf[hdrLen + 5] & 0xFF) == 0x02
                        && (buf[hdrLen + 6] & 0xFF) == 0x01
                        && (buf[hdrLen + 11] & 0xFF) == 0x0A) {
                    int seqId = (buf[hdrLen + 7] & 0xFF)
                            | ((buf[hdrLen + 8] & 0xFF) << 8)
                            | ((buf[hdrLen + 9] & 0xFF) << 16)
                            | ((buf[hdrLen + 10] & 0xFF) << 24);
                    int mlen = buf[hdrLen + 12] & 0xFF;
                    if (13 + mlen <= bodyLen) {
                        out.add(new SapMsg(seqId, Arrays.copyOfRange(buf, hdrLen + 13, hdrLen + 13 + mlen)));
                    }
                }
                dropFront(total);
            }
            return out;
        }
    }
}
