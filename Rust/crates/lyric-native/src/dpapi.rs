use std::{ffi::c_void, ptr, slice};

#[repr(C)]
struct Blob {
    size: u32,
    content: *mut u8,
}

#[link(name = "crypt32")]
extern "system" {
    fn CryptUnprotectData(
        input: *const Blob,
        desc: *mut *mut u16,
        entropy: *const Blob,
        reserved: *mut c_void,
        prompt: *mut c_void,
        flags: u32,
        output: *mut Blob,
    ) -> i32;
}

#[link(name = "kernel32")]
extern "system" {
    fn LocalFree(memory: *mut c_void) -> *mut c_void;
}

struct Plaintext(Blob);
impl Drop for Plaintext {
    fn drop(&mut self) {
        unsafe {
            for i in 0..self.0.size as usize {
                self.0.content.add(i).write_volatile(0);
            }
            LocalFree(self.0.content.cast());
        }
    }
}

pub fn unprotect<T>(
    ciphertext: &[u8],
    context: Option<&[u8]>,
    parse: impl FnOnce(&[u8]) -> Option<T>,
) -> Option<T> {
    if ciphertext.is_empty() || ciphertext.len() > 48 * 1024 {
        return None;
    }
    // The DPAPI input buffers are read-only despite the DATA_BLOB field type.
    let input = Blob {
        size: ciphertext.len() as u32,
        content: ciphertext.as_ptr().cast_mut(),
    };
    let context = context.map(|bytes| Blob {
        size: bytes.len() as u32,
        content: bytes.as_ptr().cast_mut(),
    });
    let mut output = Blob {
        size: 0,
        content: ptr::null_mut(),
    };
    let ok = unsafe {
        CryptUnprotectData(
            &input,
            ptr::null_mut(),
            context.as_ref().map_or(ptr::null(), |blob| blob),
            ptr::null_mut(),
            ptr::null_mut(),
            1,
            &mut output,
        )
    };
    if ok == 0 || output.content.is_null() {
        return None;
    }
    let plaintext = Plaintext(output);
    parse(unsafe { slice::from_raw_parts(plaintext.0.content, plaintext.0.size as usize) })
}
