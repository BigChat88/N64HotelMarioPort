# port/n64/Dockerfile - libdragon (n64brew/libdragon) built and installed on top of its own toolchain image.
# tools/build_n64.py builds it with the libdragon checkout as the context:
#   docker build -t n64hm-toolchain <libdragon>                       (the toolchain, from libdragon's Dockerfile)
#   docker build -t n64hm-libdragon -f port/n64/Dockerfile <libdragon>
FROM n64hm-toolchain
COPY . /libdragon
RUN cd /libdragon && make -j"$(nproc)" install tools-install && rm -rf /libdragon/build
