FROM ubuntu:24.04
COPY tools /opt/circuitalive/tools
RUN bash /opt/circuitalive/tools/circuitalive/release/build-deb.sh tools
WORKDIR /work
