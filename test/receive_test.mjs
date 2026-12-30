// Keep one entry point for CTest and for node --test. Each suite can also run alone.
import './receive/connection.mjs';
import './receive/media.mjs';
import './receive/documents.mjs';
import './receive/paging.mjs';
import './receive/refresh.mjs';
import './receive/publishing.mjs';
import './receive/transfers.mjs';
import './receive/selection.mjs';
