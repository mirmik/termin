import pytest


@pytest.fixture
def new_document(request):
    from termin.gui_native import tc_ui_document_create, tc_ui_document_destroy

    def create():
        document = tc_ui_document_create()

        def release():
            if document.valid:
                tc_ui_document_destroy(document)

        request.addfinalizer(release)
        return document

    return create


@pytest.fixture
def document(new_document):
    return new_document()
