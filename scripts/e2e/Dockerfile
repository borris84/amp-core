# Build and test environment for the end-to-end tests (see README.md).
FROM debian:trixie
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -qq && apt-get install -y -qq \
    cmake build-essential git xxd wget rsync python3-minimal \
    libasound2-dev libcurl4-gnutls-dev libusb-1.0-0-dev libopus-dev \
    && rm -rf /var/lib/apt/lists/*
