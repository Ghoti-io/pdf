/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io PDF.
 *
 * Ghoti.io PDF is free software: you can redistribute it and/or modify it under
 * the terms of the GNU Lesser General Public License version 3 as published by
 * the Free Software Foundation.
 *
 * Ghoti.io PDF is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public License for more
 * details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * PDFBox and the public-key handler.
 *
 * <pre>
 * PubSecPeer write &lt;plain.pdf&gt; &lt;directory&gt; &lt;keys&gt;   pb-*.pdf
 * PubSecPeer read &lt;directory&gt; &lt;keys&gt;                open gl-*.pdf
 * </pre>
 */

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.nio.file.Files;
import java.security.KeyFactory;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.cert.Certificate;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.security.spec.PKCS8EncodedKeySpec;
import java.util.Arrays;
import java.util.Base64;
import org.apache.pdfbox.Loader;
import org.apache.pdfbox.pdmodel.PDDocument;
import org.apache.pdfbox.pdmodel.encryption.AccessPermission;
import org.apache.pdfbox.pdmodel.encryption.PublicKeyProtectionPolicy;
import org.apache.pdfbox.pdmodel.encryption.PublicKeyRecipient;
import org.apache.pdfbox.text.PDFTextStripper;

public class PubSecPeer {
  static X509Certificate certificate(String keys, String who) throws Exception {
    try (InputStream in = new FileInputStream(keys + "/" + who + ".cert.der")) {
      return (X509Certificate) CertificateFactory.getInstance("X.509").generateCertificate(in);
    }
  }

  static byte[] keystore(String keys, String who) throws Exception {
    String pem = new String(Files.readAllBytes(new File(keys + "/" + who + ".key.pem").toPath()))
        .replaceAll("-----[A-Z ]+-----", "").replaceAll("\\s", "");
    PrivateKey key = KeyFactory.getInstance(who.equals("carol") ? "EC" : "RSA")
        .generatePrivate(new PKCS8EncodedKeySpec(Base64.getDecoder().decode(pem)));
    KeyStore store = KeyStore.getInstance("PKCS12");
    store.load(null, null);
    store.setKeyEntry("k", key, "x".toCharArray(), new Certificate[] {certificate(keys, who)});
    ByteArrayOutputStream out = new ByteArrayOutputStream();
    store.store(out, "x".toCharArray());
    return out.toByteArray();
  }

  static void write(String plain, String directory, String keys) throws Exception {
    for (int bits : new int[] {40, 128, 256}) {
      PublicKeyProtectionPolicy policy = new PublicKeyProtectionPolicy();
      for (String who : new String[] {"alice", "bob"}) {
        PublicKeyRecipient recipient = new PublicKeyRecipient();
        recipient.setX509(certificate(keys, who));
        AccessPermission permission = new AccessPermission();
        permission.setCanPrint(who.equals("alice"));
        recipient.setPermission(permission);
        policy.addRecipient(recipient);
      }
      policy.setEncryptionKeyLength(bits);
      policy.setPreferAES(true);
      try (PDDocument document = Loader.loadPDF(new File(plain))) {
        document.protect(policy);
        document.save(directory + "/pb-" + bits + ".pdf");
      }
    }
  }

  static int read(String directory, String keys) throws Exception {
    int failed = 0;
    File[] files = new File(directory).listFiles(
        (d, name) -> name.startsWith("gl-") && name.endsWith(".pdf"));
    Arrays.sort(files);
    for (File file : files) {
      for (String who : new String[] {"alice", "bob", "carol"}) {
        if (who.equals("carol") != file.getName().equals("gl-ec.pdf")) {
          continue;
        }
        try (PDDocument document = Loader.loadPDF(file, "x",
            new ByteArrayInputStream(keystore(keys, who)), "k")) {
          AccessPermission p = document.getCurrentAccessPermission();
          String text = new PDFTextStripper().getText(document).trim().replace('\n', ' ');
          System.out.println("PDFBox " + file.getName() + " as " + who + ": print " + p.canPrint()
              + ", owner " + p.isOwnerPermission() + ", text [" + text + "]");
          failed |= text.isEmpty() ? 1 : 0;
        } catch (Exception e) {
          System.out.println("PDFBox " + file.getName() + " as " + who + ": " + e);
          // PDFBox opens key transport only.
          failed |= file.getName().equals("gl-ec.pdf") ? 0 : 1;
        }
      }
    }
    return failed;
  }

  public static void main(String[] args) throws Exception {
    if (args[0].equals("write")) {
      write(args[1], args[2], args[3]);
    } else {
      System.exit(read(args[1], args[2]));
    }
  }
}
