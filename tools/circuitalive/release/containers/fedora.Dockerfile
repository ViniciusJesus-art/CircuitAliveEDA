FROM fedora:44
COPY tools /opt/circuitalive/tools
RUN bash /opt/circuitalive/tools/circuitalive/release/build-linux.sh tools
WORKDIR /work
