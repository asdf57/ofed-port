FROM debian:bookworm
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    build-essential bc bison flex libelf-dev libssl-dev cpio kmod xz-utils ca-certificates \
    python3 perl rsync dwarves lsof pciutils procps file quilt autoconf automake libtool \
    genisoimage debhelper dh-dkms dkms devscripts python3-distutils \
    libssl-dev zlib1g-dev libibmad-dev libexpat1-dev liblzma-dev libsqlite3-dev libcurl4-openssl-dev lsb-release fakeroot dpkg-dev \
    && rm -rf /var/lib/apt/lists/*
