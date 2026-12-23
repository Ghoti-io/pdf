// SPDX-License-Identifier: LGPL-3.0-only
//
// Ask EU DSS about a signed document.
//
//   dss-validate --version
//   dss-validate [--trust CERTIFICATE] DOCUMENT
//
// Prints "signatures N", then one line per signature: its indication and sub
// indication. Exit status 0 when DSS could read the document.

import eu.europa.esig.dss.model.DSSDocument;
import eu.europa.esig.dss.model.FileDocument;
import eu.europa.esig.dss.spi.DSSUtils;
import eu.europa.esig.dss.spi.validation.CommonCertificateVerifier;
import eu.europa.esig.dss.spi.x509.CommonTrustedCertificateSource;
import eu.europa.esig.dss.validation.SignedDocumentValidator;
import eu.europa.esig.dss.validation.reports.Reports;
import java.io.File;

public final class Validate {
  public static void main(String[] args) throws Exception {
    if (args.length == 1 && args[0].equals("--version")) {
      System.out.println("DSS " + System.getProperty("dss.version"));
      return;
    }
    CommonCertificateVerifier verifier = new CommonCertificateVerifier();
    int at = 0;
    if (args.length == 3 && args[0].equals("--trust")) {
      CommonTrustedCertificateSource trusted = new CommonTrustedCertificateSource();
      trusted.addCertificate(DSSUtils.loadCertificate(new File(args[1])));
      verifier.setTrustedCertSources(trusted);
      at = 2;
    }
    if (args.length != at + 1) {
      System.err.println("usage: dss-validate [--trust CERTIFICATE] DOCUMENT");
      System.exit(2);
    }
    DSSDocument document = new FileDocument(args[at]);
    SignedDocumentValidator validator = SignedDocumentValidator.fromDocument(document);
    validator.setCertificateVerifier(verifier);
    Reports reports = validator.validateDocument();
    var simple = reports.getSimpleReport();
    var ids = simple.getSignatureIdList();
    System.out.println("signatures " + ids.size());
    for (String id : ids) {
      System.out.println(simple.getIndication(id) + " " + simple.getSubIndication(id));
    }
  }
}
