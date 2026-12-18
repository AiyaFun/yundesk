package cn.crossdesk.mobile;

import android.util.Base64;

import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import javax.crypto.Mac;
import javax.crypto.spec.SecretKeySpec;

/**
 * Cross-platform authenticated encryption (SHA-256-CTR + HMAC-SHA256) for self-hosted
 * server endpoints ("host:port" <-> "YDS-..."). Byte-identical with Desktop C++
 * server_endpoint_shield.h so encrypted access codes work seamlessly across Desktop & Mobile.
 */
public final class ServerEndpointShield {
    public static final String PREFIX = "YDS-";
    private static final String ENC_DOMAIN = "YunDesk-Endpoint-Shield-Enc-v1::iyunci.cn";
    private static final String MAC_DOMAIN = "YunDesk-Endpoint-Shield-Mac-v1::iyunci.cn";
    private static final byte[] AAD = "YDS1".getBytes(StandardCharsets.UTF_8);
    private static final int NONCE_LEN = 8;
    private static final int TAG_LEN = 12;
    private static final Pattern TOKEN_PATTERN = Pattern.compile("YDS-[A-Za-z0-9_-]{24,400}");
    private static final SecureRandom RNG = new SecureRandom();

    public static final class Endpoint {
        public final String host;
        public final int port;

        public Endpoint(String host, int port) {
            this.host = host;
            this.port = port;
        }
    }

    private ServerEndpointShield() {}

    private static byte[] sha256(byte[]... parts) throws Exception {
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        for (byte[] p : parts) {
            if (p != null && p.length > 0) md.update(p);
        }
        return md.digest();
    }

    private static byte[] hmacSha256(byte[] key, byte[]... parts) throws Exception {
        Mac mac = Mac.getInstance("HmacSHA256");
        mac.init(new SecretKeySpec(key, "HmacSHA256"));
        for (byte[] p : parts) {
            if (p != null && p.length > 0) mac.update(p);
        }
        return mac.doFinal();
    }

    private static byte[] streamXor(byte[] kEnc, byte[] nonce, byte[] input) throws Exception {
        byte[] out = new byte[input.length];
        int blocks = (input.length + 31) / 32;
        byte[] ctr = new byte[4];
        for (int b = 0; b < blocks; b++) {
            ctr[0] = (byte) ((b >>> 24) & 0xFF);
            ctr[1] = (byte) ((b >>> 16) & 0xFF);
            ctr[2] = (byte) ((b >>> 8) & 0xFF);
            ctr[3] = (byte) (b & 0xFF);
            byte[] ks = sha256(kEnc, nonce, ctr);
            int base = b * 32;
            int limit = Math.min(32, input.length - base);
            for (int i = 0; i < limit; i++) {
                out[base + i] = (byte) (input[base + i] ^ ks[i]);
            }
        }
        return out;
    }

    public static String encrypt(String host, int port) {
        if (host == null) return "";
        String cleanHost = host.trim();
        if (cleanHost.isEmpty() || port < 1 || port > 65535) return "";
        try {
            byte[] kEnc = sha256(ENC_DOMAIN.getBytes(StandardCharsets.UTF_8));
            byte[] kMac = sha256(MAC_DOMAIN.getBytes(StandardCharsets.UTF_8));
            byte[] nonce = new byte[NONCE_LEN];
            RNG.nextBytes(nonce);
            byte[] plain = (cleanHost + ":" + port).getBytes(StandardCharsets.UTF_8);
            byte[] cipher = streamXor(kEnc, nonce, plain);
            byte[] fullTag = hmacSha256(kMac, AAD, nonce, cipher);

            byte[] packet = new byte[NONCE_LEN + cipher.length + TAG_LEN];
            System.arraycopy(nonce, 0, packet, 0, NONCE_LEN);
            System.arraycopy(cipher, 0, packet, NONCE_LEN, cipher.length);
            System.arraycopy(fullTag, 0, packet, NONCE_LEN + cipher.length, TAG_LEN);

            String b64 = Base64.encodeToString(packet,
                    Base64.URL_SAFE | Base64.NO_PADDING | Base64.NO_WRAP);
            return PREFIX + b64;
        } catch (Exception e) {
            return "";
        }
    }

    public static boolean containsToken(String text) {
        return text != null && TOKEN_PATTERN.matcher(text).find();
    }

    public static Endpoint decrypt(String rawInput) {
        if (rawInput == null || rawInput.isEmpty()) return null;
        Matcher m = TOKEN_PATTERN.matcher(rawInput);
        String token;
        if (m.find()) {
            token = m.group();
        } else if (rawInput.trim().startsWith("YDS:")) {
            token = PREFIX + rawInput.trim().substring(4);
        } else {
            return null;
        }
        String b64 = token.substring(PREFIX.length());
        try {
            byte[] packet = Base64.decode(b64, Base64.URL_SAFE);
            if (packet == null || packet.length <= NONCE_LEN + TAG_LEN + 2 || packet.length > 320) {
                return null;
            }
            int cipherLen = packet.length - NONCE_LEN - TAG_LEN;
            byte[] nonce = new byte[NONCE_LEN];
            byte[] cipher = new byte[cipherLen];
            byte[] tag = new byte[TAG_LEN];
            System.arraycopy(packet, 0, nonce, 0, NONCE_LEN);
            System.arraycopy(packet, NONCE_LEN, cipher, 0, cipherLen);
            System.arraycopy(packet, NONCE_LEN + cipherLen, tag, 0, TAG_LEN);

            byte[] kEnc = sha256(ENC_DOMAIN.getBytes(StandardCharsets.UTF_8));
            byte[] kMac = sha256(MAC_DOMAIN.getBytes(StandardCharsets.UTF_8));
            byte[] expectedFull = hmacSha256(kMac, AAD, nonce, cipher);
            int diff = 0;
            for (int i = 0; i < TAG_LEN; i++) {
                diff |= (tag[i] ^ expectedFull[i]);
            }
            if (diff != 0) return null;

            byte[] plain = streamXor(kEnc, nonce, cipher);
            String decoded = new String(plain, StandardCharsets.UTF_8);
            int colon = decoded.lastIndexOf(':');
            if (colon <= 0 || colon >= decoded.length() - 1) return null;
            String host = decoded.substring(0, colon).trim();
            int port = Integer.parseInt(decoded.substring(colon + 1).trim());
            if (host.isEmpty() || host.length() > 253 || port < 1 || port > 65535) return null;
            return new Endpoint(host, port);
        } catch (Exception e) {
            return null;
        }
    }
}
