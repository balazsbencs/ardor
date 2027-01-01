package server

import (
	"errors"
	"log"
	"net/http"

	"ardor.local/managerd/internal/upload"
)

const (
	maxBackupBytes = 4 << 30
	// The engine uses a maximum of 4 s of an impulse response, and a NAM model
	// is a few megabytes. This limit is far above both.
	maxAssetBytes = 64 << 20
)

func writeUploadError(w http.ResponseWriter, code string, err error) {
	switch {
	case errors.Is(err, upload.ErrTooLarge):
		writeError(w, http.StatusRequestEntityTooLarge, "upload_too_large", err.Error())
	case errors.Is(err, upload.ErrStorage):
		// The quotes keep the message on one line of the log.
		log.Printf("store upload: %q", err)
		writeError(w, http.StatusInternalServerError, code, err.Error())
	default:
		writeError(w, http.StatusBadRequest, code, err.Error())
	}
}

func closeUpload(form *upload.Form) {
	if err := form.Close(); err != nil {
		log.Printf("remove staged upload: %q", err)
	}
}
