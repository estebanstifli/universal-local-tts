# A real Linux desktop to try the programs by hand, in a container: Xfce on an X server that is
# seen through VNC (and through a browser, with noVNC), with applications to select text in.
# It is built on the test image, so it has Speech Dispatcher and PulseAudio already.
#
#   sh scripts/docker/run-linux-desktop.sh --deb <the package> --models-dir <folder>
#
# Firefox comes from Mozilla's own package repository: Ubuntu's is a snap, which does not run
# in a container. Its signing key is checked against the fingerprint Mozilla publishes.
FROM utts-linux-test
USER root
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends wget gnupg \
    && install -d -m 0755 /etc/apt/keyrings \
    && wget -q https://packages.mozilla.org/apt/repo-signing-key.gpg -O /etc/apt/keyrings/packages.mozilla.org.asc \
    && gpg -n -q --import --import-options import-show /etc/apt/keyrings/packages.mozilla.org.asc \
       | grep -q 35BAA0B33E9EB396F59CA838C0BA5CE6DC6315A3 \
    && echo "deb [signed-by=/etc/apt/keyrings/packages.mozilla.org.asc] https://packages.mozilla.org/apt mozilla main" \
       > /etc/apt/sources.list.d/mozilla.list \
    && printf 'Package: *\nPin: origin packages.mozilla.org\nPin-Priority: 1000\n' > /etc/apt/preferences.d/mozilla \
    && apt-get update && apt-get install -y --no-install-recommends \
        xfce4 xfce4-terminal mousepad xterm dbus-x11 at-spi2-core \
        tigervnc-standalone-server tigervnc-tools novnc websockify \
        firefox libreoffice-writer orca sqlite3 x11-utils imagemagick fonts-dejavu fonts-liberation \
    && rm -rf /var/lib/apt/lists/*
COPY linux-desktop-start.sh /usr/local/bin/utts-desktop-start
RUN chmod 755 /usr/local/bin/utts-desktop-start
EXPOSE 6080
CMD ["/usr/local/bin/utts-desktop-start"]
