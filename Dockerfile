FROM gcc:13-bookworm AS build

WORKDIR /app
COPY . .
RUN make server

FROM debian:bookworm-slim

WORKDIR /app
COPY --from=build /app/build/server /app/server

EXPOSE 5555
CMD ["/app/server", "5555"]
