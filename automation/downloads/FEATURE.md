# automation/downloads

Category: juggler
Prefs: none read directly
Test: juggler/tests/download_complete_follows_the_idl.test.mjs; end to end in the wrapper (tests/test_download_is_intercepted_e2e.py)

## What it does

Juggler (juggler/TargetRegistry.js) owns the downloads its client asked for
(Browser.setDownloadOptions). In nsExternalAppHandler::OnStartRequest, before
SetUpTempFile, StealthDownloadIntercept asks it. When it takes the download,
the saver writes straight to the file it chose, with no nsITransfer and no
downloads UI, and exactly one onDownloadComplete follows (from OnSaveComplete
or Cancel; the error name is empty on success). With no interceptor, or one that
declines or throws, Firefox behaves as stock.

Juggler installs the interceptor at startup with
nsIExternalHelperAppService.setDownloadInterceptor. The method is declared in
nsIExternalHelperAppService.idl because an XPIDL method can only be declared
inside its own interface.

## Our files

- `uriloader/exthandler/StealthDownloadInterceptor.idl`: nsIDownloadInterceptor
  (interceptDownloadRequest, onDownloadComplete).
- `uriloader/exthandler/StealthDownloadIntercept.h/.cpp`: Start, Complete, the
  saver setup and `nsExternalHelperAppService::SetDownloadInterceptor`.

## Copies of Mozilla code

Both are in StealthDownloadIntercept.cpp and declared in the mirror ledger:

- `download-saver-setup`: the saver setup of nsExternalAppHandler::SetUpTempFile.
- `download-channel-prep`: the channel preparation OnStartRequest does after
  SetUpTempFile (download flag, data: URI allowance).

## Hooks in Mozilla files

- `uriloader/exthandler/moz.build`: the IDL and the .cpp.
- `nsExternalHelperAppService.cpp`: the include; `Start` in OnStartRequest, after
  the early returns (spam, forbidden download, content process), because it reads
  mSourceUrl and mBrowsingContext which the function sets up above; `Complete` at
  the end of OnSaveComplete and of Cancel.
- `nsExternalHelperAppService.h`: `mInterceptor`, `mStealthIntercepted` and a
  friend declaration in each of the two classes.
- `nsIExternalHelperAppService.idl`: the include of our IDL and
  `setDownloadInterceptor`.

## Tests

`tests/test_download_is_intercepted_e2e.py` in the wrapper:

- Start and the OnSaveComplete hook: a clicked download and a navigation that
  ends in a download are reported and saved.
- The Cancel hook: a canceled download reports once, as canceled.
- Negative control: a context without download options gets no event and
  Firefox handles the file.

`juggler/tests/download_complete_follows_the_idl.test.mjs`: onDownloadComplete
takes the arguments the IDL gives.
