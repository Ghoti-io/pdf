# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# Run PubSecPeer.java in the image that holds PDFBox:
#     pubsec_box.sh <class directory> <arguments of PubSecPeer>...
set -e
classes=$1
shift
jars=$(find /root/.m2 -name '*.jar' | grep -E '/(pdfbox|pdfbox-io|fontbox|commons-logging|bcprov-jdk18on|bcpkix-jdk18on|bcutil-jdk18on)/' | tr '\n' ':')
mkdir -p "$classes"
javac -d "$classes" -cp "$jars" tools/crypt/PubSecPeer.java
java -cp "$jars$classes" PubSecPeer "$@"
