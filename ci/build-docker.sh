#!/bin/sh

set -e
set -x

docker_file=${docker_file:-winehq}
docker_tag=drmingw-$docker_file

# Only interactive from the terminal's foreground process group, as otherwise
# the terminal stops docker (SIGTTIN) when it reads stdin, e.g., when run as a
# background job.
if test -t 0 -a -t 1 && test "$(ps -o pgid= -p $$)" = "$(ps -o tpgid= -p $$)"
then
    interactive=true
else
    interactive=false
fi

docker_run () {
    docker run \
	    --rm \
	    -i=$interactive \
	    --tty=$interactive \
	    -v "$PWD:$PWD" \
	    -w "$PWD" \
	    -e "BUILD_DIR=$PWD/build/docker-$docker_file" \
	    -e "COVERAGE=${COVERAGE:-0}" \
	    -e "CI_STAGE=${CI_STAGE:-all}" \
	    -e "TARGETS=${TARGETS:-}" \
	    -e "PACKAGE=${PACKAGE:-${CI:-}}" \
	    -u "$(id -u):$(id -g)" \
	    $docker_tag \
	    "$@"
}

if ! docker buildx version
then
   echo 'error: docker buildx plugin required (sudo apt install docker-buildx)' 1>&2
   exit 1
fi

if [ "$GITHUB_ACTIONS" = true ]
then
    # https://docs.docker.com/build/cache/backends/gha/
    docker buildx build \
        -t $docker_tag \
        --cache-from type=gha,scope=$docker_file \
        --cache-to type=gha,mode=max,scope=$docker_file \
        --load \
        -f ci/docker/$docker_file.Dockerfile ci/docker
else
    docker buildx build -t $docker_tag -f ci/docker/$docker_file.Dockerfile ci/docker
fi

# Set `build_script=ci/build-clang.sh` to build and run Clang tests.
docker_run ${build_script:-ci/build.sh} "$@"
