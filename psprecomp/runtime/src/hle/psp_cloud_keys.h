// OAuth client of this project's Google Cloud app ("TVs and Limited Input devices" type, scope drive.file only: the app
// sees only files it created itself). For this client type Google does not treat the secret as confidential (it ships
// in every installed app); it identifies the project for quota and consent, and cannot access anyone's Drive without
// that person's own sign-in.
#pragma once

#define PSP_GOOGLE_CLIENT_ID "56854558926-kfbg391eldnbmehuocps99gj29vmhbqq.apps.googleusercontent.com"
#define PSP_GOOGLE_CLIENT_SECRET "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"
