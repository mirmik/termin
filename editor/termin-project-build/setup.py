#!/usr/bin/env python3

from setuptools import find_namespace_packages, setup
from termin_build.versioning import public_version


setup(
    name="termin-project-build",
    version=public_version(),
    license="Apache-2.0",
    description="Packaged project build pipeline for Termin",
    author="mirmik",
    author_email="mirmikns@yandex.ru",
    python_requires=">=3.14",
    packages=find_namespace_packages(
        where="python",
        include=["termin.project_build", "termin.project_build.*"],
    ),
    package_dir={"": "python"},
    install_requires=[
        "termin-base",
        "termin-scene",
        "termin-project",
        "termin-project-modules",
        "termin-bootstrap",
        "termin-components-foliage",
        "termin-prefab",
        "termin-modules",
        "termin-default-assets",
        "termin-stdlib",
        "termin-glb",
        "termin-glb-adapters",
        "termin-materials",
        "termin-shader-runtime",
        "termin-gui-native",
        "packaging",
    ],
    zip_safe=False,
)
