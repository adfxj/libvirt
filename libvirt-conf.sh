#!/bin/bash

SRCDIR=$(pwd)
BUILDDIR=$SRCDIR/local-build
RPMBUILDDIR=$BUILDDIR/rpmbuild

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
    echo "build rpm"

    # generate tar.gz
    meson dist --no-tests

    [ $? -ne 0 ] && echo "failed to make dist" && exit 1

    mkdir -pv rpmbuild/{BUILD,BUILDROOT,RPMS,SOURCES,SPECS,SRPMS}

    cp $BUILDDIR/meson-dist/libvirt-*.tar.xz $RPMBUILDDIR/SOURCES/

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
    exit 0
}

function build_raw {
    ../autogen.sh --prefix=/usr \
        --with-qemu \
        --with-remote \
        --with-libvirtd \
        --with-dtrace   \
        --without-hyperv \
        --without-lxc \
        --without-vbox \
        --without-vmware \
        --without-openvz \
        --with-default-editor=vi

    [ $? -eq 0 ] && make -j 20 && exit 0
    exit 1
}

function main {
    while getopts "dp" arg; do
        case $arg in
            d)
		shift
                echo "make debug"
                MODE=2
                ;;
            p)
		shift
                echo "package and archive the rpms"
                PACK=1
                ;;
            ?)
                echo "invalid argument: $arg"
                exit 2
                ;;
        esac
    done

    [ $MODE -eq 1 ] && build_rpm
    [ $MODE -eq 2 ] && build_raw

    echo "invalid MODE: $MODE"
    exit 2
}

### main ###
[ -d $BUILDDIR ] && rm -rf $BUILDDIR

mkdir $BUILDDIR

# set up meson build dir
meson setup $BUILDDIR 

pushd $BUILDDIR
main $@

popd
