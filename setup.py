import platform
import sys

from setuptools import Extension, setup

arch = 'arm64' if platform.machine().lower() in ('arm64', 'aarch64') else 'x64'
libraries = ['datachannel', 'ssl', 'crypto', 'juice', 'usrsctp']
extra_compile_args = ['-std=c++17']
extra_link_args = []

if sys.platform.startswith('linux'):
    triplet = f'{arch}-linux'
    extra_link_args = ['-Wl,--exclude-libs,ALL']

if sys.platform == 'darwin':
    triplet = f'{arch}-osx'

if sys.platform == 'win32':
    triplet = f'{arch}-windows-static-md'
    libraries = ['datachannel', 'libssl', 'libcrypto', 'juice', 'usrsctp']
    libraries += ['ws2_32', 'iphlpapi', 'bcrypt', 'crypt32', 'advapi32', 'user32']
    extra_compile_args = ['/std:c++17']

ext = Extension(
    name='datachannel',
    sources=['./datachannel.cpp'],
    include_dirs=[f'vcpkg_installed/{triplet}/include'],
    library_dirs=[f'vcpkg_installed/{triplet}/lib'],
    libraries=libraries,
    extra_compile_args=extra_compile_args,
    extra_link_args=extra_link_args,
)

setup(
    name='datachannel',
    version='0.5.0',
    description='Peer-to-peer sockets for Python games',
    long_description=open('README.md').read(),
    long_description_content_type='text/markdown',
    url='https://github.com/szabolcsdombi/datachannel',
    license='MIT',
    license_files=['LICENSE', 'licenses/*'],
    py_modules=['_datachannel'],
    ext_modules=[ext],
    python_requires='>=3.9',
)
