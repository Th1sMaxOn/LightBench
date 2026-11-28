IMAGE ?= lightbench-build:lab2
.DEFAULT_GOAL := image

.PHONY: build-lab5
build-lab5: image
	docker run --rm -e LIGHTBENCH_BASE=$(shell git rev-parse --short=7 HEAD) -v "$(CURDIR):/workspace" -w /workspace $(IMAGE) make -C firmware LAB4=1 LAB5=1 BUILD_DIR=build-lab5-product all

.PHONY: image build clean

image:
	docker build -t $(IMAGE) docker

build: image
	docker run --rm -e LIGHTBENCH_BASE=$(shell git rev-parse --short=7 HEAD) -v "$(CURDIR):/workspace" -w /workspace \
		--user "$(shell id -u):$(shell id -g)" $(IMAGE) \
		make -C firmware BUILD_DIR=build-adc-independent all

clean:
	$(MAKE) -C firmware clean

.PHONY: check test sanitize coverage test-linux
check:
	python3 tools/check_project.py
test: check
	$(MAKE) -C tests test
	python3 tests/test_export.py
	python3 tests/test_check_project.py
sanitize: check
	$(MAKE) -C tests sanitize
test-linux: image
	docker run --rm -v "$(CURDIR):/workspace" -w /workspace --user "$(shell id -u):$(shell id -g)" $(IMAGE) make test sanitize
coverage: image
	docker run --rm -v "$(CURDIR):/workspace" -w /workspace --user "$(shell id -u):$(shell id -g)" $(IMAGE) python3 tools/coverage.py

.PHONY: build-lab4 build-lab4-diagnostic
build-lab4: image
	docker run --rm -e LIGHTBENCH_BASE=$(shell git rev-parse --short=7 HEAD) -v "$(CURDIR):/workspace" -w /workspace $(IMAGE) make -C firmware LAB4=1 BUILD_DIR=build-lab4-final all
build-lab4-diagnostic: image
	docker run --rm -e LIGHTBENCH_BASE=$(shell git rev-parse --short=7 HEAD) -v "$(CURDIR):/workspace" -w /workspace $(IMAGE) make -C firmware LAB4=1 DIAGNOSTIC=1 BUILD_DIR=build-lab4-diag all
