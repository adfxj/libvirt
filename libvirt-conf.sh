#!/bin/bash

SRCDIR=$(pwd)
BUILDDIR=$SRCDIR/local-build
RPMBUILDDIR=$BUILDDIR/rpmbuild
MESONBUILDDIR=$SRCDIR/meson-build

# 1: build rpm
# 2: run meson dist
MODE=1
PACK=0

function archive_rpms {
    if [ $PACK -eq 1 ];then
        id=`git rev-parse --short HEAD`
        name=libvirt-6.9-$id
        mkdir $name
        cp -r ./rpmbuild/RPMS/x86_64/libvirt-* $name
        tar -czvf  $name.tar.gz $name
    fi
}

function build_rpm {
    [ -d $BUILDDIR ] && rm -rf $BUILDDIR

    mkdir $BUILDDIR

    echo "build rpm"

    # generate tar.gz
    local meson_version=$(meson --version)
    if [[ $meson_version < "0.54.2" ]]; then
	    meson setup $BUILDDIR -Dtests=disabled
	    pushd $BUILDDIR
	    meson dist
    else
	    meson setup $BUILDDIR 
	    pushd $BUILDDIR
	    meson dist --no-tests
    fi

    [ $? -ne 0 ] && echo "failed to make dist" && exit 1

    mkdir -pv rpmbuild/{BUILD,BUILDROOT,RPMS,SOURCES,SPECS,SRPMS}

    cp $BUILDDIR/meson-dist/libvirt-*.tar.xz $RPMBUILDDIR/SOURCES/

    export OMP_PROC_BIND=FALSE

    rpmbuild -D "_topdir $RPMBUILDDIR" \
        -D "_without_sanlock 1" \
        -D "_without_storage_gluster 1" \
        -D "_without_fuse 1" \
        -D "_without_esx 1" \
        -D "_without_lxc 1" \
        -D "_without_vbox 1" \
        -D "_without_vmware 1" \
        -D "_without_hyperv 1" \
        -D "_without_storage_zfs 1" \
        -D "_without_firewalld 1" \
        -D "_without_firewalld_zone 1" \
        -D "_without_storage_sheepdog 1" \
        -D "_without_storage_iscsi_direct 1" \
        -D "_with_storage_rbd 1" \
        -D "_without_libxl 1" \
        -ba $BUILDDIR/libvirt.spec

    [ $? -ne 0 ] && exit 1

    archive_rpms

    popd
    exit 0
}

function build_binary {
    # set up meson build dir
    rm -rf $MESONBUILDDIR && mkdir $MESONBUILDDIR
    meson setup $MESONBUILDDIR .
    meson configure --prefix=/usr \
        -Ddriver_qemu=enabled \
        -Ddriver_remote=enabled \
        -Ddriver_libvirtd=enabled \
        -Ddriver_dtrace=enabled \
        -Ddriver_hyperv=disabled \
        -Ddriver_vbox=disabled \
        -Ddriver_vmware=disabled \
        -Ddriver_openvs=disabled

    meson compile -C $MESONBUILDDIR
    meson test -C $MESONBUILDDIR
    exit 0
}

function build_raw {
    [ ! -d $MESONBUILDDIR ] && echo "build directory not exists"
    # set up meson build dir
    meson compile -C $MESONBUILDDIR
    meson test -C $MESONBUILDDIR
    exit 0
}
function main {
    while getopts "dmp" arg; do
        case $arg in
            d)
		shift
                echo "debug make"
                MODE=3
                ;;
            m)
		shift
                echo "meson make "
                MODE=2
                ;;
            p)
		shift
                echo "package and archive the rpms"
                MODE=1
                PACK=1
                ;;
            ?)
                echo "invalid argument: $arg"
                exit 1
                ;;
        esac
    done

    [ $MODE -eq 1 ] && build_rpm
    [ $MODE -eq 2 ] && build_binary
    [ $MODE -eq 3 ] && build_raw

    echo "invalid MODE: $MODE"
    exit 1
}

### main ###
main $@
