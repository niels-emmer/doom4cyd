# GbaWadUtil build/run image for hosts without Qt6 (macOS dev). CI builds it natively on Linux.
FROM ubuntu:24.04
RUN apt-get update -qq \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends \
      build-essential qt6-base-dev qt6-base-dev-tools libqt6svg6-dev \
 && rm -rf /var/lib/apt/lists/*
COPY . /opt/gbawadutil
RUN cd /opt/gbawadutil && ./build.sh
WORKDIR /opt/gbawadutil
ENTRYPOINT ["/opt/gbawadutil/GbaWadUtil/GbaWadUtil"]
