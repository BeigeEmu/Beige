# Fedora RPM spec file for Beige including roms
#
# To create RPM files from this spec file, run the following commands:
#  sudo dnf install rpm-build
#  mkdir -p ~/rpmbuild/{BUILD,RPMS,SOURCES,SPECS,SRPMS}
#
# copy this Beige.spec file to ~/rpmbuild/SPECS and run the following commands:
#  cd ~/rpmbuild
#  sudo dnf builddep SPECS/Beige.spec
#  rpmbuild --undefine=_disable_source_fetch -ba SPECS/Beige.spec
#
# After a successful build, you can install the RPMs as follows:
#  sudo dnf install RPMS/$(uname -m)/Beige-3* RPMS/noarch/Beige-roms*

%global romver 7.0

Name:		Beige
Version:	0.1
Release:	1%{?dist}
Summary:	Classic PC emulator
License:	GPLv2+
URL:		https://beigeemu.github.io/

Source0:	https://github.com/Xeon3D/Beige/archive/refs/tags/v%{version}.tar.gz
Source1:	https://github.com/BeigeEmu/Beige-romset/archive/refs/heads/main.zip

BuildRequires: cmake
BuildRequires: desktop-file-utils
BuildRequires: extra-cmake-modules
BuildRequires: fluidsynth-devel
BuildRequires: freetype-devel
BuildRequires: gcc-c++
BuildRequires: libFAudio-devel
BuildRequires: libappstream-glib
BuildRequires: libatomic
BuildRequires: libevdev-devel
BuildRequires: libslirp-devel
BuildRequires: libxkbcommon-x11-devel
BuildRequires: libXi-devel
BuildRequires: ninja-build
BuildRequires: openal-soft-devel
BuildRequires: qt6-linguist
BuildRequires: qt6-qtbase-private-devel
BuildRequires: qt6-qtbase-static
BuildRequires: rtmidi-devel
BuildRequires: wayland-devel
BuildRequires: SDL2-devel

Requires: hicolor-icon-theme
Requires: fluid-soundfont-gm
Requires: Beige-roms

%description
Beige is a hypervisor and IBM PC system emulator that specializes in
running old operating systems and software designed for IBM
PC systems and compatibles from 1981 through fairly recent
system designs based on the PCI bus.

It supports various models of PCs, graphics and sound cards, and CPUs.

%package	roms
Summary:	ROMs for use with Beige
Version:	%{romver}
License:	Proprietary
BuildArch:	noarch

%description	roms
Collection of ROMs for use with Beige.

%prep
%autosetup -p1 -a1

%build
%ifarch x86_64
  %cmake -DRELEASE=on
%else
  %ifarch arm aarch64
    %cmake -DRELEASE=on
  %else
    %cmake -DRELEASE=on -DDYNAREC=off
  %endif
%endif
%cmake_build

%install
# install base package
%cmake_install

# install roms
pushd Beige-romset-main
  mkdir -p %{buildroot}%{_datadir}/%{name}/roms
  cp -a * %{buildroot}%{_datadir}/%{name}/roms/
popd

# files part of the main package
%files
%license COPYING
%{_bindir}/Beige
%{_datadir}/applications/net.beige.Beige.desktop
%{_metainfodir}/net.beige.Beige.metainfo.xml
%{_datadir}/icons/hicolor/*/apps/net.beige.Beige.png
%{_udevrulesdir}/70-beige-usb-passthrough.rules

# files part of the rom package
%files roms
%license  Beige-romset-main/LICENSE
%{_datadir}/%{name}/roms

%changelog
* Sat Aug 31 Jasmine Iwanek <jriwanek[AT]gmail.com> 0.1-1
- Bump release
