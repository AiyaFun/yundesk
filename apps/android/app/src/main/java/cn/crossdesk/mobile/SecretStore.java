package cn.crossdesk.mobile;

import android.content.Context;
import android.content.SharedPreferences;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.Base64;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;

/** Server-scoped credentials encrypted with a non-exportable Android Keystore key. */
final class SecretStore {
    private static final String ALIAS = "crossdesk.signaling.v1";
    private final SharedPreferences preferences;
    SecretStore(Context context) { preferences = context.getSharedPreferences("identities", Context.MODE_PRIVATE); }
    private SecretKey createKey(KeyStore store) throws Exception {
        KeyGenerator generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore");
        generator.init(new KeyGenParameterSpec.Builder(ALIAS,
                KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
                .setKeySize(256)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                .setRandomizedEncryptionRequired(true)
                .build());
        return generator.generateKey();
    }
    private SecretKey key() throws Exception {
        KeyStore store = KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        if (!store.containsAlias(ALIAS)) {
            return createKey(store);
        }
        try {
            SecretKey existing = (SecretKey) store.getKey(ALIAS, null);
            if (existing != null) return existing;
        } catch (java.security.UnrecoverableKeyException ignored) {
        }
        try { store.deleteEntry(ALIAS); } catch (Exception ignored) {}
        return createKey(store);
    }
    String get(String scope) throws Exception {
        String stored = preferences.getString(scope, "");
        if (stored.isEmpty()) return "";
        String[] parts = stored.split(":", 2);
        if (parts.length != 2) throw new IllegalStateException("Invalid credential record");
        try {
            Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
            cipher.init(Cipher.DECRYPT_MODE, key(), new GCMParameterSpec(128, Base64.decode(parts[0], Base64.NO_WRAP)));
            cipher.updateAAD(scope.getBytes(StandardCharsets.UTF_8));
            return new String(cipher.doFinal(Base64.decode(parts[1], Base64.NO_WRAP)), StandardCharsets.UTF_8);
        } catch (android.security.keystore.KeyPermanentlyInvalidatedException invalidated) {
            remove(scope);
            KeyStore store = KeyStore.getInstance("AndroidKeyStore");
            store.load(null);
            try { store.deleteEntry(ALIAS); } catch (Exception ignored) {}
            return "";
        }
    }
    void remove(String scope) { preferences.edit().remove(scope).apply(); }
    void put(String scope, String credential) throws Exception {
        Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
        try {
            cipher.init(Cipher.ENCRYPT_MODE, key());
        } catch (android.security.keystore.KeyPermanentlyInvalidatedException invalidated) {
            KeyStore store = KeyStore.getInstance("AndroidKeyStore");
            store.load(null);
            try { store.deleteEntry(ALIAS); } catch (Exception ignored) {}
            cipher.init(Cipher.ENCRYPT_MODE, createKey(store));
        }
        cipher.updateAAD(scope.getBytes(StandardCharsets.UTF_8));
        String value = Base64.encodeToString(cipher.getIV(), Base64.NO_WRAP) + ":" +
                Base64.encodeToString(cipher.doFinal(credential.getBytes(StandardCharsets.UTF_8)), Base64.NO_WRAP);
        if (!preferences.edit().putString(scope, value).commit()) throw new IllegalStateException("Credential save failed");
    }
}
